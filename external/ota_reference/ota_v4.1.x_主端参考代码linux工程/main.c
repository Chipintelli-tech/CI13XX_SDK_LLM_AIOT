/**
 * @file main.c
 * @brief OTA主端参考代码入口，演示完整的OTA升级流程
 *
 * 用法：./ota_main <串口设备路径> <OTA固件路径>
 * 示例：./ota_main /dev/ttyS0 ota_firmware.bin
 */

#include <sys/types.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdbool.h>
#include <stdint.h>
#include <time.h>
#include <semaphore.h>
#include <sys/types.h>   
#include <sys/ipc.h>   
#include <sys/msg.h> 
#include <fcntl.h>
#include "cias_ota_config.h"

void delay_ms(int ms_timout)
{
    struct timespec delay = { .tv_sec = 0, .tv_nsec = 1000000 }; // 1ms
    delay.tv_nsec = delay.tv_nsec*ms_timout;
    nanosleep(&delay, NULL);
}

extern int uart_msgid;
int main(int argc, char *argv[])
{
    int ret = 0, read_len = 0;
    key_t key;
    if (argc < 3)
    {
        printf("请输入升级固件路径和串口号\r\n");
        return 0;
    }
    printf("start  ota main ...\r\n");
     if ((key = ftok(".", 'a')) == -1) {
        perror("ftok");
        exit(1);
    }
    uart_msgid = msgget(key, 0666);
    if (uart_msgid != -1) {
        printf("发现旧的消息队列 (msgid=%d)，正在清理...\n", uart_msgid);
        
        // 方案A：删除消息队列
        if (msgctl(uart_msgid, IPC_RMID, NULL) == -1) {
            perror("msgctl IPC_RMID");
            // 继续尝试创建，可能部分清理失败
        } else {
            printf("旧消息队列已删除\n");
        }
    }
    // 创建一个消息队列，返回消息队列标识符msgid
    if ((uart_msgid = msgget(key, IPC_CREAT|0666)) == -1) {
        perror("msgget");
        exit(1);
    } 
    printf("uart_msgid %d\r\n", uart_msgid);
    ota_uart_init(argv[1]);
    cias_ota_data_init();
    //发送消息进入OTA模式
    if(!enter_ota_mode())
    {
        printf("enter_ota_mode erro\r\n");
        return -1;
    }
    //获取OTA固件软件版本号
    if(!get_ota_firnware_version(argv[2]))
    {
        printf("get_ota_firnware_version erro\r\n");
        return -1;
    } 
    //OTA版本号和参数设置及校验
    if (!ota_check_version())  
    {
        printf("ota_check_version erro\r\n");
        goto ota_end;
    } 
    uint8_t ota_ci = 1;//升级语音端
    uint8_t ota_dev = 0;//升级下挂设备
    if(ota_ci)
    {
        //OTA启动 0x00:升级语音端 0x01：升级下挂设备
        if (!ota_start(0x00))  
        {
            printf("ota开始失败\r\n");
            goto ota_end;
        }
        else
        {
            if(!ota_transport_firmware())
            {
                goto ota_end;
            }
        }
    }

    if(ota_dev)
    {

        if (!ota_start(0x01))  
        {
            printf("ota开始失败\r\n");
            goto ota_end;
        }
        else
        {
            //设置透传参数
            if (!ota_relay_set())
            {
                goto ota_end;
            }
            //下发中继的消息，帧格式与其他消息一致，数据部分可按照自身协议更改，可参考如下代码
            //语音端可处理最大长度数据4k+10
            // if(!get_ota_firnware_version(argv[2]))
            // {
            //     printf("get_ota_firnware_version erro\r\n");
            //     return -1;
            // } 
        }
    }
ota_end:
    ota_end();
    printf("ota end\r\n");
    return 0;
}