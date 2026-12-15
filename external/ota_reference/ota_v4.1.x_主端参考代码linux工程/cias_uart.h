/**
 * @file cias_uart.h
 * @brief OTA主端串口通信接口，基于Linux UART和System V消息队列
 *
 * 串口接收线程将数据写入消息队列，OTA主循环从消息队列读取响应。
 * UART_RCV_BUF_SIZE需容纳最大OTA帧（4096数据+帧头帧尾）。
 */
#ifndef __CIAS_UART_H__
#define __CIAS_UART_H__
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <termios.h>
#include <errno.h>
#include <limits.h>
#include <asm/ioctls.h>
#include <time.h>
#include <pthread.h>
#include <sys/ioctl.h>
#include <sys/epoll.h>
#include <string.h>
#define UART_RCV_BUF_SIZE 4104            // 容纳最大OTA包(4096)+帧头(5)+CRC(2)+帧尾(1)                    
typedef struct {
	int	cfd;
	int nNode;
}UART_THREAD_CMD;

typedef struct {  
    long int mtype;  
    char mtext[UART_RCV_BUF_SIZE];
} uart_msg_t;
int ota_uart_init(char *uart_port_name);
int ota_uart_set_new_baud(int baud);
void set_speed (int fd, int speed);
int uart_open(char *port);
int uart_set(int cfd, int speed, int flow_ctrl, int databits, int stopbits, int parity);
int uart_init(int cfd, int speed, int flow_ctrl, int databits, int stopbits, int parity);
int uart_send(int cfd, char *send_buf, int data_len);
int uart_thread_start(int *cfd);   //串口线程启动函数
int uart_read_thread(int *cfd);    //串口线程数据处理函数
#endif   //__CIAS_UART_H__
