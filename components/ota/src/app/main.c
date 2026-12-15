/**
 * @file main.c
 * @brief 示例程序
 * @version 1.0.0
 * @date 2021-03-19
 *
 * @copyright Copyright (c) 2019  Chipintelli Technology Co., Ltd.
 *
 */
#include <stdio.h>
#include <malloc.h>
#include "FreeRTOS.h"
#include "task.h"
#include "sdk_default_config.h"
#include "ci130x_core_eclic.h"
#include "ci130x_spiflash.h"
#include "ci130x_gpio.h"
#include "audio_play_api.h"
#include "audio_play_decoder.h"
#include "ci_flash_data_info.h"
// #include "ci130x_audio_capture.h"
#include "board.h"
#include "ci130x_uart.h"
#include "flash_manage_outside_port.h"
#include "ci130x_dpmu.h"
#include "ci130x_mailbox.h"
#include "ci130x_nuclear_com.h"
#include "flash_control_inner_port.h"
#include "romlib_runtime.h"
#include "audio_in_manage_inner.h"
#include "ci_log.h"
#include "status_share.h"
#include "platform_config.h"
#include "asr_api.h"
#include "alg_preprocess.h"
#include "ci130x_iwdg.h"
#include "ota_config.h"

/**
 * @brief 硬件初始化
 *          这个函数主要用于系统上电后初始化硬件寄存器到初始值，配置中断向量表初始化芯片io配置时钟
 *          配置完成后，系统时钟配置完毕，相关获取clk的函数可以正常调用
 */
static void hardware_default_init(void)
{
    /* 配置外设复位，硬件外设初始化 */
    extern void SystemInit(void);
    SystemInit();

    /* 设置中断优先级分组 */
    eclic_priority_group_set(ECLIC_PRIGROUP_LEVEL3_PRIO0);

    /* 开启全局中断 */
    eclic_global_interrupt_enable();

    enable_mcycle_minstret();

    init_platform();

    /* 初始化maskrom lib */
    maskrom_lib_init();

#if !(USE_INNER_LDO3)
    dpmu_ldo3_en(false);
    dpmu_config_update_en(DPMU_UPDATE_EN_NUM_LDO3);
#endif

    // DMA通道中断开启
    scu_set_dma_mode(DMAINT_SEL_CHANNELALL);
    scu_set_device_reset(HAL_GDMA_BASE);
    scu_set_device_reset_release(HAL_GDMA_BASE);
}

/*
 * @brief 看门狗初始化
 */
static void iwdg_done(void)
{
    iwdg_init_t init;
    init.irq = iwdg_irqen_enable;
    init.res = iwdg_resen_enable;
    init.count = ((get_src_clk()/0x10)*6);/* IWDG时钟从src_clk经过16分频得到, 当前配置为6秒*/
    scu_set_device_gate(IWDG, ENABLE);
    dpmu_iwdg_reset_system_config();
    iwdg_init(IWDG,init);
}

/**
 * @brief 用于平台初始化相关代码
 *
 * @note 在这里初始化硬件需要注意：
 *          由于部分驱动代码中使用os相关接口，在os运行前调用这些接口会导致中断被屏蔽
 *          其中涉及的驱动包括：QSPIFLASH、DMA、I2C、SPI
 *          所以这些外设的初始化需要放置在vTaskVariablesInit进行。
 *          如一定需要（非常不建议）在os运行前初始化这些驱动，请仔细确认保证：
 *              1.CONFIG_DIRVER_BUF_USED_FREEHEAP_EN  宏配置为0
 *              2.DRIVER_OS_API                     宏配置为0
 */
static int platform_init(void)
{
#if CONFIG_CI_LOG_UART
    ci_log_init(); // 初始化日志模块
#if COMMAND_LINE_CONSOLE_EN
    vUARTCommandConsoleStart(256, 4);
#endif
#endif

#if CONFIG_SYSTEMVIEW_EN
    /* 初始化SysView RTT，仅用于调试 */
    SEGGER_SYSVIEW_Conf();
    /* 使用串口方式输出sysview信息 */
    vSYSVIEWUARTInit();
    ci_logdebug(CI_LOG_DEBUG, "Segger Sysview Control Block Detection Address is 0x%x\n", &_SEGGER_RTT);
#endif

    return 0;
}

/**
 * @brief sdk上电信息打印
 *
 */
static void welcome(void)
{
    mprintf("\r\n");
    mprintf("\r\n");
    mprintf("\033[1;32mWelcome to CI130x_SDK_%s_%d.%d.%d (OTA %s)\033[0;39m\r\n",
               SDK_TYPE,
               SDK_VERSION, SDK_SUBVERSION, SDK_REVISION,
               OTA_VERSION);
    // 实际主频检查
    if (abs(((int)get_ipcore_clk()) - ((int)MAIN_FREQUENCY)) > 10000000)
    {
        mprintf("PLL config err!\n");
        while (1)
            ;
    }
}

static void ota_task_init(void *p_arg)
{
    /* OTA 固件需要擦写全片, 初始化时不启用 flash 写保护 */
    flash_init(QSPI0, DISABLE);
    iwdg_done();
    ota_reason_t ota_reason = check_ota_finish();
    iwdg_feed(IWDG);
    if (!ota_reason)
    {
        uint32_t RunAddr = load_user_code2();
        if (RunAddr != (uint32_t)-1)
        {
            mprintf("jump_to %x\r\n", RunAddr);
            jump_to(RunAddr);
        }
        ota_reason = OTA_LOAD_ERR;
    }
    mprintf("enter ota mode, reason:%d\r\n", ota_reason);
    xTaskCreate(ota_main_task, "ota_main_task", 512, (void *)&ota_reason, 4, NULL);
    while (1)
    {
        static uint32_t count = 0;
        iwdg_feed(IWDG);
        count++ ;
        if(count % 20 == 0){
            /* OTA 固件不含 ASR 组件, 只统计系统堆 */
            mprintf("system heap min free:%dKB\n", xPortGetMinimumEverFreeHeapSize() / 1024);
            mprintf("system heap free:%dKB\n", xPortGetFreeHeapSize() / 1024);
        }
        vTaskDelay(pdMS_TO_TICKS(3000));
    }
}
/**
 * @brief
 *
 */
int main(void)
{
    hardware_default_init();

    /*平台相关初始化*/
    platform_init();

    /* 版本信息 */
    welcome();

    xTaskCreate(ota_task_init, "ota_task_init", 300, NULL, 4, NULL);
    /*   */
    /* 启动调度，开始执行任务 */
    vTaskStartScheduler();

    while (1)
    {
    }
}
