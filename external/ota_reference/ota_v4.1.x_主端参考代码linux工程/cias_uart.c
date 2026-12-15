/**
 * @file cias_uart.c
 * @brief OTA主端串口通信实现，包含串口初始化、数据收发和接收线程
 *
 * 接收线程以0xFF帧尾为分隔符，将完整帧写入System V消息队列，
 * OTA主循环通过msgrcv从消息队列读取设备端响应。
 */
#include <semaphore.h>
#include "cias_uart.h"
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/signal.h>
#include <fcntl.h>
#include <linux/serial.h>
#include "cias_ota_config.h"
extern int uart_msgid;
extern int ota_uart_fd;
// 升级串口参数设置
int ota_uart_init(char *uart_port_name)
{
    if(!ota_uart_fd)
        uart_close(ota_uart_fd);
    if ((ota_uart_fd = uart_open(uart_port_name)) <= 0)
    {
        printf("open %s error:\r\n", uart_port_name);
        return -1;
    }
    // 初始化串口
    if ((uart_init(ota_uart_fd, OTA_UART_BAUDRATE, 0, 8, 1, 'N')) < 0)
    {
        printf("uart %s init error:\r\n", uart_port_name);
        return -1;
    }
    uart_thread_start(&ota_uart_fd);          // 启动串口接收线程
}
int ota_uart_set_new_baud(int baud)
{
    uart_init(ota_uart_fd, baud, 0, 8, 1, 'N');
}
int uart_open(char *port)
{
    int cfd;
    struct termios opt;
    cfd = open(port, O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (cfd < 0)
    {
        perror(port);
        return -1;
    }
    printf("uart_open:%s success...\r\n", port);
    /*测试是否为终端设备*/
    if (0 == isatty(STDIN_FILENO))
    {
        perror("standard input is not a terminal device\n");
        return -1;
    }
    else
    {
#ifdef OUT_DEBUG_INFO
        printf("isatty success! %s\n", port);
#endif
/*         struct serial_struct serial;
        ioctl(cfd, TIOCGSERIAL, &serial);
        serial.xmit_fifo_size = 10*1024; //1M
        ioctl(cfd, TIOCSSERIAL, &serial); */
    }
    return cfd;
}

void set_speed (int fd, int speed)
{
    int i;
    int status;
    struct termios Opt;
    tcgetattr (fd, &Opt);
 switch (speed) {
    case 1200: speed = B1200;
        break;
    case 1800: speed = B1800;
        break;
    case 2400: speed = B2400;
        break;
    case 4800: speed = B4800;
        break;
    case 9600: speed = B9600;
        break;
    case 19200: speed = B19200;
        break;
    case 38400: speed = B38400;
        break;
    case 57600: speed = B57600;
        break;
    case 115200: speed = B115200;
        break;
    case 230400: speed = B230400;
        break;
    case 460800: speed = B460800;
        break;
    case 500000: speed = B500000;
        break;
    case 2000000: speed = B2000000;
        break;
    default:    //默认配置为115200
        speed = B115200;
        printf("default baud rate: 115200\n");
        break;
    }

    if (0 > cfsetspeed(&Opt, speed)) {
        fprintf(stderr, "cfsetspeed error: %s\n", strerror(errno));
        return -1;
    }
}

/*******************************************************************
 * 名称：                uart_set
 * 功能：                设置串口数据位，停止位和效验位
 * 入口参数：             cfd         串口文件描述符
 *                      speed      串口速度
 *                      flow_ctrl  数据流控制
 *                      databits   数据位   取值为 7 或者8
 *                      stopbits   停止位   取值为 1 或者2
 *                      parity     效验类型 取值为N,E,O,,S
 *******************************出口参数：              正确返回为1，错误返回为0
 *******************************************************************/
int uart_set(int cfd, int speeds, int flow_ctrl, int databits, int stopbits, int parity)
{
   struct termios new_cfg = {0};   //将new_cfg对象清零
    speed_t speed;

    /* 设置为原始模式 */
    cfmakeraw(&new_cfg);

    /* 使能接收 */
    new_cfg.c_cflag |= CREAD;

    /* 设置波特率 */
    printf("baud rate: %d\n", speeds);
    switch (speeds) {
    case 1200: speed = B1200;
        break;
    case 1800: speed = B1800;
        break;
    case 2400: speed = B2400;
        break;
    case 4800: speed = B4800;
        break;
    case 9600: speed = B9600;
        break;
    case 19200: speed = B19200;
        break;
    case 38400: speed = B38400;
        break;
    case 57600: speed = B57600;
        break;
    case 115200: speed = B115200;
        break;
    case 230400: speed = B230400;
        break;
    case 460800: speed = B460800;
        break;
    case 921600: speed = B921600;
        break;    
    case 1000000: speed = B1000000;
        break;
    case 2000000: speed = B2000000;
        break;
    default:    //默认配置为115200
        speed = B115200;
        printf("default baud rate: 115200\n");
        break;
    }

    if (0 > cfsetspeed(&new_cfg, speed)) {
        fprintf(stderr, "cfsetspeed error: %s\n", strerror(errno));
        return -1;
    }

    /* 设置数据位大小 */
    new_cfg.c_cflag &= ~CSIZE;  //将数据位相关的比特位清零
    switch (databits) {
    case 5:
        new_cfg.c_cflag |= CS5;
        break;
    case 6:
        new_cfg.c_cflag |= CS6;
        break;
    case 7:
        new_cfg.c_cflag |= CS7;
        break;
    case 8:
        new_cfg.c_cflag |= CS8;
        break;
    default:    //默认数据位大小为8
        new_cfg.c_cflag |= CS8;
        printf("default data bit size: 8\n");
        break;
    }

    /* 设置奇偶校验 */
    switch (parity) {
    case 'N':       //无校验
        new_cfg.c_cflag &= ~PARENB;
        new_cfg.c_iflag &= ~INPCK;
        break;
    case 'O':       //奇校验
        new_cfg.c_cflag |= (PARODD | PARENB);
        new_cfg.c_iflag |= INPCK;
        break;
    case 'E':       //偶校验
        new_cfg.c_cflag |= PARENB;
        new_cfg.c_cflag &= ~PARODD; /* 清除PARODD标志，配置为偶校验 */
        new_cfg.c_iflag |= INPCK;
        break;
    default:    //默认配置为无校验
        new_cfg.c_cflag &= ~PARENB;
        new_cfg.c_iflag &= ~INPCK;
        printf("default parity: N\n");
        break;
    }

    /* 设置停止位 */
    switch (stopbits) {
    case 1:     //1个停止位
        new_cfg.c_cflag &= ~CSTOPB;
        break;
    case 2:     //2个停止位
        new_cfg.c_cflag |= CSTOPB;
        break;
    default:    //默认配置为1个停止位
        new_cfg.c_cflag &= ~CSTOPB;
        printf("default stop bit size: 1\n");
        break;
    }

    /* 将MIN和TIME设置为0 */
    //new_cfg.c_cc[VTIME] = 312;
    //new_cfg.c_cc[VMIN] = 10;

    new_cfg.c_lflag &= ~(ICANON | ECHO | ECHOE | ISIG); /*Input LOCAL*/
    new_cfg.c_oflag &= ~OPOST; /*Output*/
    new_cfg.c_iflag &= ~(IXON | IXOFF | IXANY |BRKINT | ICRNL | ISTRIP );

    /* 清空缓冲区 */
    if (0 > tcflush(cfd, TCIOFLUSH)) {
        fprintf(stderr, "tcflush error: %s\n", strerror(errno));
        return -1;
    }

    /* 写入配置、使配置生效 */
    if (0 > tcsetattr(cfd, TCSANOW, &new_cfg)) {
        fprintf(stderr, "tcsetattr error: %s\n", strerror(errno));
        return -1;
    }

    /* 配置OK 退出 */
    return 0;
}
/*******************************************************************
 * 名称：                 uart_init()
 * 功能：                 串口初始化
 * 入口参数：              cfd           文件描述符
 *                       speed     串口速度
 *                       flow_ctrl   数据流控制
 *                       databits    数据位   取值为 7 或者8
 *                       stopbits   停止位   取值为 1 或者2
 *                       parity     效验类型 取值为N,E,O,,S
 * 出口参数：        正确返回为1，错误返回为0
 *******************************************************************/
int uart_init(int cfd, int speeds, int flow_ctrl, int databits, int stopbits, int parity)
{
    int ret;
    // 设置串口数据帧格式设置串口数据帧格式
    if (uart_set(cfd, speeds, flow_ctrl, databits, stopbits, parity) == -1)
    {
        perror("uart_set error:\n");
        return -1;
    }
    else
    {
#ifdef OUT_DEBUG_INFO
        printf("uart_init successful \n");
#endif
        return 0;
    }
}
/***********************************************************************
 * Function：uart_thread_start
 * Description：轮询节点数据
 * Input parameters：cfd:串口文件描述符
 * Output parameters：NULL
 * Return value：空
 * Others： 
 ***********************************************************************/
int uart_thread_start(int *cfd)
{
    int ret = -1;
    static pthread_t uart_read_pid; // 读串口数据线程id
    ret = pthread_create(&uart_read_pid, NULL, (void *)uart_read_thread, (void *)cfd);
    if (ret != 0)
    {
        perror("uart_queue_write_id thread create error:\n");
        return -1;
    }
    else
    {
        //   pthread_join(uart_read_pid, NULL); // 启用读串口数据
#ifdef OUT_DEBUG_INFO
        printf("uart_read_pid thread create successful \n");
#endif
    }
    return 0;
}
/*******************************************************************
 * 名称：                uart_queue_write_thread()
 * 描述：                该函数用于实现从串口中不断读取数据，然后将读取到的数据写入队列
 * 功能：                发送数据
 * 入口参数：            fd:文件描述符
 *                     rcv_buf    :存放串口发送数据
 *                     data_len    :一帧数据的个数
 * 出口参数：        正确返回为1，错误返回为0
 *******************************************************************/
#define FALSE -1
#define TRUE 0
#define flag 1
#define noflag 0
 
int wait_flag = noflag;
int STOP = 0;
int res;
void signal_handler_IO (int status)
{
  printf ("received SIGIO signale.\n");
  wait_flag = noflag;
}

int uart_read_thread(int *cfd)
{
    int recv_len = 0;
    unsigned char uart_recv_data[UART_RCV_BUF_SIZE];
    uart_msg_t uart_msg;
    struct sigaction saio;
    fd_set rd;

    saio.sa_handler = signal_handler_IO;
    sigemptyset (&saio.sa_mask);
    saio.sa_flags = 0;
    saio.sa_restorer = NULL;
    sigaction (SIGIO, &saio, NULL);
    while(1)
    {
        FD_ZERO(&rd);
        FD_SET(*cfd, &rd);
        while(FD_ISSET(*cfd, &rd))
        {
            if(select(*cfd+1, &rd, NULL,NULL,NULL) < 0)
            {
                perror("select error\n");
            }
            else
            {
                memset(uart_recv_data, 0, UART_RCV_BUF_SIZE);
                //nRetCode = uart_read(*cfd, uart_recv_data, UART_RCV_BUF_SIZE, uart_recv_data);
                recv_len = read(*cfd, uart_recv_data, UART_RCV_BUF_SIZE);
                if (recv_len > 0)
                {
                    printf("read uart data nRetCode = %d, ", recv_len);
                    for (int i = 0; i < recv_len ; i++)
                    {
                        printf("%02x ", uart_recv_data[i]);
                    }  
                    printf("\r\n");
                    static int offset = 0;    
                    if(uart_recv_data[recv_len-1] == 0xff)
                    {
                        uart_msg.mtype = 1;
                        //printf("uart_msg\r\n");   
                        memcpy(&uart_msg.mtext[offset], uart_recv_data, recv_len);
                        offset += recv_len;
                        if(offset <= UART_RCV_BUF_SIZE)
                        {
                            msgsnd(uart_msgid, (void*)&uart_msg, offset+1, 0);
                        }
                        offset = 0;
                    }
                    else
                    {
                        memcpy(&uart_msg.mtext[offset], uart_recv_data, recv_len);
                        offset += recv_len;
                    }
                }
            }
        }
    }
}
int uart_read(int cfd, char *read_buf, int nMaxLen, char *pPath)
{
    int nDelayLop;
    int nRetCode;
    nDelayLop = 0;
    do
    {
        nRetCode = read(cfd, read_buf, nMaxLen);
    } while (((nDelayLop++) < 500) && (nRetCode <= 0));
    return nRetCode;
}

/*******************************************************************
 * 名称：                uart_send()
 * 功能：                发送数据
 * 入口参数：        fd                  :文件描述符
 *                              send_buf    :存放串口发送数据
 *                              data_len    :一帧数据的个数
 * 出口参数：        正确返回为1，错误返回为0
 *******************************************************************/
int uart_send(int cfd, char *send_buf, int data_len)
{
    for (size_t i = 0; i < 43; i++)
	{
		printf(" %02x", (uint8_t)send_buf[i]);
	}  
    printf("\r\n");
    int len = 0;
    len = write(cfd, send_buf, data_len);
    if (len == data_len)
    {
        return len;
    }
    else
    {
        tcflush(cfd, TCOFLUSH);
        return -1;
    } 
}
/******************************************************
 * 名称：                uart_close()
 * 功能：                关闭串口并返回串口设备文件描述
 * 入口参数：        fd    :文件描述符
 * 出口参数：        void
 *******************************************************************/
void uart_close(int cfd)
{
    if (cfd > 0)
        close(cfd);
}
