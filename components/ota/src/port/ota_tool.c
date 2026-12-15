#include <stdio.h>
#include <string.h>
#include <malloc.h>
#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"
#include "timers.h"
#include "ci_flash_data_info.h"
#include "user_config.h"
#include "ci_log.h"
#include "crc.h"
#include "ci130x_dpmu.h"
#include "ci130x_spiflash.h"
#include "ota_config.h"
#include "flash_manage_outside_port.h"
#include "status_share.h"

extern char SRAM_START_ADDR;
extern uint32_t g_flash_protect_end;

int32_t post_ota_write_flash(char *buf, uint32_t addr, uint32_t size)
{
    //小于0x6000或者在0xA000~code2之间是不允许修改的区域
    if (addr < 0x6000 || (addr >= 0xA000 && addr < g_flash_protect_end))
    {
        mprintf("[o] partition offset 0x%x in protected area\r\n", addr);
        return -1;
    }
    flash_write(QSPI0, addr, (uint32_t)buf, size);
}

int32_t post_ota_erase_flash(uint32_t addr, uint32_t size)
{
    //小于0x6000或者在0xA000~code2之间是不允许修改的区域
    if (addr < 0x6000 || (addr >= 0xA000 && addr < g_flash_protect_end))
    {
        mprintf("[o] partition offset 0x%x in protected area\r\n", addr);
        return -1;
    }
    mprintf("erase 0x%x %d\r\n", addr, size);
    flash_erase(QSPI0, addr, size);
}

int32_t post_ota_read_flash(char *buf, uint32_t addr, uint32_t size)
{
    flash_read(QSPI0, buf, addr, size);
}

void jump_to(unsigned int addr)
{
    __asm volatile("jr %0" ::"r"(addr));
}

static uint32_t load_user_code_v1(load_info_v1_t *load_info_v1_p, uint32_t user_code_addr_in_flash, uint32_t size)
{
    if (load_info_v1_p->load_addr == SRAM_START_ADDR)
    {
        // 只用SRAM,直接LOAD
        post_ota_read_flash(load_info_v1_p->load_addr, user_code_addr_in_flash, size);
    }
    return load_info_v1_p->run_addr;
}

static uint32_t load_user_code_v2(load_info_v2_t *load_info_v2_p, uint32_t user_code_addr_in_flash, uint32_t size)
{
    mprintf("load v2 0x%x 0x%x %d\r\n", load_info_v2_p->load_addr, user_code_addr_in_flash, size);
    post_ota_read_flash(load_info_v2_p->load_addr, user_code_addr_in_flash, size);
    return load_info_v2_p->run_addr;
}

/* 以分区表存储的crc为静态基准重算整个分区：两段bin范围取SRAM(被校验对象，不依赖第二次flash读)，
   其余(头部/gap/尾部)取flash，避免load与verify两次读取共享同一故障导致漏检 */
static int verify_loaded_code(partition_table_t *pt, usercode_header_t *uh,
                              uint32_t load_addr0, uint32_t load_addr1)
{
    char *buf = pvPortMalloc(OTA_CHECK_LENGTH);
    if (!buf)
    {
        mprintf("[o] verify malloc error line:%d\r\n", __LINE__);
        return -1;
    }
    uint16_t crc = 0;
    for (uint32_t pos = 0; pos < pt->user_code2_size;)
    {
        uint32_t len;
        if (load_addr0 && uh->usercode0_size && pos == uh->usercode0_addr)
        {
            len = uh->usercode0_size;
            crc = crc16_ccitt(crc, (const uint8_t *)load_addr0, len);
        }
        else if (load_addr1 && uh->usercode1_size && pos == uh->usercode1_addr)
        {
            len = uh->usercode1_size;
            crc = crc16_ccitt(crc, (const uint8_t *)load_addr1, len);
        }
        else
        {
            /* flash区间截止到下一个待校验段起点，确保pos能精确命中段起始偏移 */
            len = pt->user_code2_size - pos;
            if (load_addr0 && uh->usercode0_size && pos < uh->usercode0_addr && len > uh->usercode0_addr - pos)
                len = uh->usercode0_addr - pos;
            if (load_addr1 && uh->usercode1_size && pos < uh->usercode1_addr && len > uh->usercode1_addr - pos)
                len = uh->usercode1_addr - pos;
            if (len > OTA_CHECK_LENGTH)
                len = OTA_CHECK_LENGTH;
            post_ota_read_flash(buf, pt->user_code2_offset + pos, len);
            crc = crc16_ccitt(crc, (const uint8_t *)buf, len);
        }
        pos += len;
    }
    vPortFree(buf);
    return crc != pt->user_code2_crc;
}

/* load_addr_out输出实际搬运到的SRAM地址，为0表示该段未搬运(如v1非SRAM模式)，调用方据此跳过校验 */
static uint32_t load_user_code(uint32_t partion_addr, uint32_t size, uint32_t *load_addr_out)
{
    uint32_t load_info_addr = partion_addr;
    char flag[8];
    *load_addr_out = 0;
    post_ota_read_flash((uint32_t)&flag, load_info_addr, sizeof(flag));
    if (strncmp(flag, "LOAD", 4))
    {
        load_info_addr = partion_addr + 0x100;
        post_ota_read_flash((uint32_t)&flag, load_info_addr, sizeof(flag));
        if (strncmp(flag, "LOAD", 4))
        {
            return (uint32_t)-1;
        }
    }

    // 加载信息有不同版本，这里需要区分版本加载。
    if (!strncmp((flag + 4), "ADDR", 4))
    {
        // V1
        load_info_v1_t load_info_v1;
        post_ota_read_flash((uint32_t)&load_info_v1, load_info_addr, sizeof(load_info_v1));
        if (load_info_v1.load_addr == SRAM_START_ADDR)
            *load_addr_out = load_info_v1.load_addr;
        return load_user_code_v1(&load_info_v1, partion_addr, size);
    }
    else if (!strncmp((flag + 4), "VER\x2", 4))
    {
        // V2
        load_info_v2_t load_info_v2;
        post_ota_read_flash((uint32_t)&load_info_v2, load_info_addr, sizeof(load_info_v2));
        *load_addr_out = load_info_v2.load_addr;
        return load_user_code_v2(&load_info_v2, partion_addr, size);
    }
    else
    {
        return (uint32_t)-1;
    }
}

uint32_t load_user_code2()
{
    partition_table_t *partition_table = pvPortMalloc(sizeof(partition_table_t));
    if (!partition_table)
    {
        mprintf("[o] malloc erro line:%d\r\n",__LINE__);
        vTaskDelay(pdMS_TO_TICKS(50));
        dpmu_software_reset_system_config();
    }
    post_ota_read_flash(partition_table, FILECONFIG_SPIFLASH_START_ADDR, sizeof(partition_table_t));
    usercode_header_t *usercode_header = pvPortMalloc(sizeof(usercode_header_t));
    if (!usercode_header)
    {
        mprintf("[o] malloc erro line:%d\r\n",__LINE__);
        vTaskDelay(pdMS_TO_TICKS(50));
        dpmu_software_reset_system_config();
    }
    uint32_t User2CodeStartAddr = partition_table->user_code2_offset;
    if (post_ota_read_flash(usercode_header, User2CodeStartAddr, sizeof(usercode_header_t)) != RETURN_OK)
    {
        post_ota_read_flash(usercode_header, User2CodeStartAddr, sizeof(usercode_header_t));
    }
    mprintf("uc num=%d\r\n", usercode_header->usercode_num);
    if (usercode_header->usercode_num == 2) // 如果有两个Bin文件，则表示双核
    {
        uint32_t flash_addr0 = usercode_header->usercode0_addr + User2CodeStartAddr;
        uint32_t flash_addr1 = usercode_header->usercode1_addr + User2CodeStartAddr;
        uint32_t load_addr0, load_addr1;
        uint32_t RunAddr0 = load_user_code(flash_addr0, usercode_header->usercode0_size, &load_addr0);
        uint32_t RunAddr1 = load_user_code(flash_addr1, usercode_header->usercode1_size, &load_addr1);
        if (RunAddr0 == (uint32_t)-1 || RunAddr1 == (uint32_t)-1)
            return (uint32_t)-1;
        /* 搬运异常时SRAM数据残缺，复位走完整的重新加载；复位未生效时返回-1进OTA模式兜底 */
        if (verify_loaded_code(partition_table, usercode_header, load_addr0, load_addr1))
        {
            mprintf("[o] load code err\r\n");
            vTaskDelay(pdMS_TO_TICKS(50));
            dpmu_software_reset_system_config();
            return (uint32_t)-1;
        }
        return RunAddr0;
    }
    else
        return (uint32_t)-1;
}

cinv_item_ret_t init_ota_mcu_status(uint8_t *flag)
{
    uint16_t real_len = 0;
    if (*flag)
    {
        return CINV_OPER_SUCCESS;
    }
    cinv_item_ret_t ret = cinv_item_read(NVDATA_ID_OTA_MCU_STATUS, sizeof(uint8_t), flag, &real_len);
    if (ret != CINV_OPER_SUCCESS)
    {
        ret = cinv_item_init(NVDATA_ID_OTA_MCU_STATUS, sizeof(uint8_t), flag);
    }
    return ret;
}

cinv_item_ret_t write_ota_mcu_status(uint8_t status)
{
    uint8_t flag = status;
    return cinv_item_write(NVDATA_ID_OTA_MCU_STATUS, sizeof(uint8_t), &flag);
}
