/**
 * @file cias_ota.c
 * @brief OTA主端参考代码，实现OTA升级的完整通信流程
 *
 * 升级流程：
 *   1. enter_ota_mode()     - 发送进入OTA模式命令
 *   2. get_ota_firnware_version() - 读取固件版本号和包数
 *   3. ota_check_version()  - 版本校验
 *   4. ota_start()          - 启动OTA
 *   5. ota_transport_firmware() - 传输固件（支持断点续传）
 *   6. ota_end()            - 结束OTA，等待设备端校验
 */
#include <sys/types.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <semaphore.h>
#include <stdint.h>
#include <stdbool.h>
#include <time.h>
#include <sys/types.h>   
#include <sys/ipc.h>   
#include <sys/msg.h> 
#include "cias_ota_config.h"
#include "cias_crc.h"
#include "cias_uart.h"

int uart_msgid = 0;
int ota_uart_fd = 0;
uint32_t file_size;
uint32_t pkg_count;
FILE* ota_file;
static cias_ota_pack_t ota_pack;
static uint8_t ota_payload_data[OTA_PACK_LENGTH + 10];
static uint8_t ota_uart_send_data[OTA_PACK_LENGTH + 10];
uint8_t firmware_soft_version[4];
static bool baud_set_flag = false;

uint16_t get_ota_pack_payload_len(cias_ota_pack_t *ota_pack)
{
    uint16_t payload_len = ota_pack->len0*256 + ota_pack->len1 - 4;
    return payload_len;
}

void cias_ota_data_init(void)
{
	ota_pack.head0 = MSG_HEAD_HIGH; 
	ota_pack.head1 = MSG_HEAD_LOW; 
	ota_pack.tail = MSG_TAIL; 
	ota_pack.data = ota_payload_data;//ota包的头尾字符是固定的,有效数据长度为OTA_PACK_LENGTH + 2
}

// 构造版本校验命令包，包含检查项和固件版本号
void cias_ota_data_check_version()
{
	uint32_t baud = OTA_UART_UPDATE_BAUDRATE;
	ota_pack.len0 = 0;
	ota_pack.len1 = 17;//帧类型长度+数据长度+crc长度+结束符长度
	ota_pack.msg_type = MSG_TYPE_OTA_VER_PARM_SET;
	ota_payload_data[0] = OTA_CHECK_SOFT_VER;
	ota_payload_data[1] = OTA_CHECK_HARD_VER;
	ota_payload_data[2] = OTA_CHECK_PID;
	ota_payload_data[3] = OTA_CHECK_CHIP_TYPE;
	ota_payload_data[4] = OTA_CHECK_FLASH_SIZE;
	ota_payload_data[5] = OTA_CHECK_PART_VER;
	memcpy(&ota_payload_data[6], firmware_soft_version, 3);
	ota_payload_data[9] = baud >> 24;
	ota_payload_data[10] = baud >> 16;
	ota_payload_data[11] = baud >> 8;
	ota_payload_data[12] = baud;
	uint16_t crc = crc16_ccitt(0, &ota_pack, 5); //帧头+帧长+帧类型
	crc = crc16_ccitt(crc, ota_payload_data, 13); //数据长度
	ota_pack.crc0 = crc/256;
	ota_pack.crc1 = crc%256; 
}

// 构造OTA启动命令包
void cias_ota_data_ota_start(uint8_t dst)
{
	ota_pack.len0 = 0;
	ota_pack.len1 = 5;//帧类型长度+数据长度+crc长度+结束符长度
	ota_pack.msg_type = MSG_TYPE_OTA_START;
	ota_payload_data[0] = dst;
	uint16_t crc = crc16_ccitt(0, &ota_pack, 5); //帧头+帧长+帧类型
	crc = crc16_ccitt(crc, ota_payload_data, 1); //数据长度
	ota_pack.crc0 = crc/256;
	ota_pack.crc1 = crc%256; 
}

// 读取OTA固件文件，获取版本号和包数
bool cias_ota_get_fw_ver(char *ota_file_name)
{
	
	ota_file = fopen(ota_file_name, "r");
	if (ota_file == NULL)
	{
		printf("升级固件打开失败!!!\r\n");
		return false;
	}
	fseek(ota_file, 0L, SEEK_END);	        // 定位到文件末尾
	file_size = ftell(ota_file);            // 得到文件大小
	pkg_count = file_size / OTA_PACK_LENGTH;
    if (file_size % OTA_PACK_LENGTH)
        pkg_count ++;                       //得到ota包的总数量
	// 版本号位于OTA固件的分区表内，偏移0x1090（0x1000分区表起始 + 0x90版本号偏移）
	fseek(ota_file, 0x1090, SEEK_SET);
	uint8_t read_soft_version[4];
	int read_len = fread(read_soft_version, sizeof(uint8_t), 4, ota_file);
	firmware_soft_version[0] = read_soft_version[2];
	firmware_soft_version[1] = read_soft_version[1];
	firmware_soft_version[2] = read_soft_version[0];
	if (read_len == 0)
		return false;
	printf("待升级固件大小:%x, 包数:%d; 版本号 %d.%d.%d\r\n", file_size, pkg_count, firmware_soft_version[0], firmware_soft_version[1], firmware_soft_version[2]);
	return true;
}


// 按包序号构造固件数据包，包号与文件偏移一一对应：包N对应文件偏移N*4096
bool cias_ota_data_firmware(uint16_t pack_count)
{
	int read_len = 0;
	ota_pack.msg_type = MSG_TYPE_OTA_FIRMWARE;
	memset(ota_payload_data, 0, OTA_PACK_LENGTH + 10);
	ota_payload_data[0] = pack_count / 256;
	ota_payload_data[1] = pack_count % 256;
	// 包号直接映射文件偏移，设备端通过pt_pkg跳包机制定位分区表
	fseek(ota_file, (uint32_t)pack_count * OTA_PACK_LENGTH, SEEK_SET);
	read_len = fread(&ota_payload_data[2], sizeof(uint8_t), OTA_PACK_LENGTH, ota_file);
	if (read_len == 0)
		return false;
	ota_pack.len0 = (read_len + 6) / 256;
	ota_pack.len1 = (read_len + 6) % 256;
	uint16_t crc = crc16_ccitt(0, &ota_pack, 5);
	crc = crc16_ccitt(crc, ota_payload_data, read_len + 2);  
	ota_pack.crc0 = crc / 256;
	ota_pack.crc1 = crc % 256;  //分两段计算crc,并转换为小端模式
	return true;
}

// 构造中继参数设置命令包
void cias_ota_data_relay()
{
	uint32_t baud = OTA_UART_BAUDRATE;//下挂设备波特率
	ota_pack.len0 = 0;
	ota_pack.len1 = 9;//帧类型长度+数据长度+crc长度+结束符长度
	ota_pack.msg_type = MSG_TYPE_OTA_RELAY_SET;//中继参数设置串口号1字节+下挂设备波特率4字节，高字节在前
	ota_payload_data[0] = OTA_UART_DEV_NUM;
	ota_payload_data[1] = baud >> 24;
	ota_payload_data[2] = baud >> 16;
	ota_payload_data[3] = baud >> 8;
	ota_payload_data[4] = baud;
	uint16_t crc = crc16_ccitt(0, &ota_pack, 5); //帧头+帧长+帧类型
	crc = crc16_ccitt(crc, ota_payload_data, 5); //数据长度
	ota_pack.crc0 = crc/256;
	ota_pack.crc1 = crc%256; 
}

void cias_ota_data_end()
{
	ota_pack.len0 = 0;
	ota_pack.len1 = 4;
	ota_pack.msg_type = MSG_TYPE_OTA_END;
	uint16_t crc = crc16_ccitt(0, &ota_pack, 5);
	ota_pack.crc0 = crc/256;
	ota_pack.crc1 = crc%256; 
}

// 将ota_pack结构体拆分为连续字节通过串口发送
int send_ota_package()
{
	printf("send_ota_package :");
	int payload_len = ota_pack.len0*256 + ota_pack.len1 - 4;
	memset(ota_uart_send_data, 0, OTA_PACK_LENGTH + 10);
	memcpy(ota_uart_send_data, &ota_pack, 5);
	printf("len:%d ",payload_len);
	if(payload_len != 0)
		memcpy(&ota_uart_send_data[5], ota_pack.data, payload_len);
	memcpy(&ota_uart_send_data[5 + payload_len], (uint8_t*)&ota_pack.crc0, 3); //分三段将ota包数据复制到uart发送缓冲区
	printf("crc:%x %x ",ota_pack.crc0,ota_pack.crc1);
	uart_send(ota_uart_fd, ota_uart_send_data, payload_len + 8);
	printf("\r\n");
	return 0;
}

// 校验设备端响应帧：帧头、帧类型、CRC
bool verify_ota_ack(uint8_t *data, const uint8_t recv_msg_type)
{
	if ((data[0] != MSG_HEAD_HIGH) || (data[1] != MSG_HEAD_LOW))
		return false;
	if (data[4] != recv_msg_type)
	{
		printf("ota_ack type erro, expect:%02x got:%02x\r\n", recv_msg_type, data[4]);
		return false;
	}
	uint16_t frame_len = data[2] * 256 + data[3];
	uint16_t crc = crc16_ccitt(0, data, frame_len + 1);
	data += (frame_len + 1);
	if ((data[0] != crc/256) || (data[1] != crc%256))
	{
		printf("verify_ota_ack crc mismatch %x, %x", crc, ((uint16_t *)data)[0]);
		return false;
	}
	else	
		return true;
}

// 从消息队列接收设备端响应，超时返回false
bool recv_ota_ack(int timeout_ms, const uint8_t recv_msg_type, uint8_t *recv_payload_data)
{
	int time_count = 0;
	uart_msg_t uart_msg;
	int read_len = 4;
	int data_length = 0;
	while (1)
	{
		read_len = msgrcv(uart_msgid, (void*)&uart_msg, UART_RCV_BUF_SIZE, 0, IPC_NOWAIT);
		if (read_len > 1 )
		{
			printf("recv ack:");
			for (int i = 0; i < read_len -1; i++)
			{
				printf("%02x ", (uint8_t)uart_msg.mtext[i]);
			} 
			printf("\r\n");
			if(!verify_ota_ack(uart_msg.mtext, recv_msg_type))
				continue;
			uint16_t frame_len = uart_msg.mtext[2] * 256 + uart_msg.mtext[3];
			memcpy(recv_payload_data, &uart_msg.mtext[5], frame_len - 4);
			return true;
		}
		else
		{
			usleep(1000); //休眠1ms
			if (time_count++ > timeout_ms)
			{
				printf("recv_package error\r\n");
				return false;
			}
		}
	}
}


bool recv_enter_ota_mode_ack(int timeout_ms)
{
	int time_count = 0;
	uart_msg_t uart_msg;
	int read_len = 4;
	int data_length = 0;
	while (1)
	{
		read_len = msgrcv(uart_msgid, (void*)&uart_msg, UART_RCV_BUF_SIZE, 0, IPC_NOWAIT);
		if (read_len > 0 )
		{
			for (int i = 0; i < read_len; i++)
			{
				printf("%02x ", (uint8_t)uart_msg.mtext[i]);
			} 
			printf("\r\n");
			if ((uint8_t)uart_msg.mtext[5] == 0x97)
			{
				printf("recv_enter_ota_mode_ack\r\n");
				return true;
			}
				
		}
		else
		{
			usleep(1000); //休眠1ms
			if (time_count++ > timeout_ms)
			{
				printf("recv_package error\r\n");
				return false;
			}
		}
	}
}

bool ota_check_version()
{
    uint8_t recv_payload_data[10];
    cias_ota_data_check_version();   
	for (int i = 0; i < 3; i++)
	{
		send_ota_package();
		if(recv_ota_ack(4000, MSG_TYPE_OTA_VER_PARM_SET_RSP, &recv_payload_data))
		{
			printf("语音芯片软件版本号: %d.%d.%d\r\n", recv_payload_data[1], recv_payload_data[2], recv_payload_data[3]);
			if (recv_payload_data[0] == 1)
			{
				printf("语音芯片软件版本号不一致，允许升级\r\n");
				return true;
			}
			else
			{
				printf("语音芯片参数校验失败：%d\r\n",recv_payload_data[4]);
				return false;
			}	
		}
	}
	return false;
}

bool ota_start(uint8_t dst)
{
    uint8_t recv_payload_data[10];
	cias_ota_data_ota_start(dst);
	for (int i = 0; i < 3; i++)
	{
		//使用默认波特率发送直到成功接收
		send_ota_package();
		if (OTA_UART_UPDATE_BAUDRATE && !baud_set_flag) // 更新波特率为OTA_UART_UPDATE_BAUDRATE,为0时不更新
		{
			delay_ms(20);
			printf("set new baud\r\n");
			ota_uart_set_new_baud(OTA_UART_UPDATE_BAUDRATE);
			baud_set_flag = true;
		}
		if (recv_ota_ack(4000, MSG_TYPE_OTA_STATUS, &recv_payload_data))
		{
			printf("语音端OTA状态: %d \r\n", recv_payload_data[0]);
			if (recv_payload_data[0] == (dst == 0 ? OTA_STA_CI : OTA_STA_DEV))//0升级语音端 1升级设备端
			{
				return true;
			}
			else if (recv_payload_data[0] == OTA_STA_FAIL)
			{
				printf("语音芯片OTA失败:%d\r\n",recv_payload_data[1]);
				return false;
			} 
			else
			{
				printf("语音芯片状态错误\r\n");
				return false;
			}	
		}
		ota_uart_set_new_baud(OTA_UART_BAUDRATE);
		baud_set_flag = false;
	}
	return false;
}

bool ota_relay_set()
{
    uint8_t recv_payload_data[10];
	cias_ota_data_relay();
	for (int i = 0; i < 3; i++)
	{
		send_ota_package();
		if(recv_ota_ack(4000, MSG_TYPE_OTA_RELAY_RSP, &recv_payload_data))
		{
			if (recv_payload_data[0])
			{
				printf("语音芯片中继ota下挂设备参数设置成功\r\n");
				return true;
			}
			else
			{
				printf("语音芯片中继ota串口或波特率设置错误\r\n");
				return false;
			}	
		}
	}
	return false;
}

bool enter_ota_mode()
{
	#if 0  // 离线算法SDK进入OTA标准协议
    uint8_t data[10] = {0xA5,0xFC,0x00,0x00,0xA1,0x97,0x00,0x38,0x01,0xFB};
	#else  // 离在线进入OTA标准协议
	uint8_t data[16] = {0xa5,0xa5,0x5a,0x5a,0x00,0x00,0x01,0x05,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00};
	#endif
	uint8_t recv_payload_data[10];
	for (int i = 0; i < 3; i++)
	{
		uart_send(ota_uart_fd, data, sizeof(data)/sizeof(data[0])); 
		// 收到状态消息认为语音端正常进入OTA模式
		if(recv_ota_ack(4000, MSG_TYPE_OTA_STATUS, &recv_payload_data))
		{
			printf("语音端OTA状态: %d 原因：%d\r\n", recv_payload_data[0], recv_payload_data[1]);
			if (recv_payload_data[0] == OTA_STA_WAITING)
			{
				printf("语音芯片等待升级\r\n");
				return true;
			}
		}
	}
	return false;
}

bool get_ota_firnware_version(char *ota_file_name)
{
    return cias_ota_get_fw_ver(ota_file_name);
}

/**
 * @brief 固件传输主循环
 *
 * 通信流程：主端等待设备端FIRMWARE_REQ → 构造对应包号数据 → 发送
 * 设备端响应格式：data[0]=状态, data[1..2]=当前包号, data[3..4]=下一期望包号
 *
 * 断点续传：设备端首请求data[3..4]直接返回续传包号，主端跳转发送
 * 传输完成：设备端data[3..4]=0xFFFF，主端返回true
 */
bool ota_transport_firmware()
{
	uint8_t recv_payload_data[10] = {0};
	uint16_t pack_current = 0;
	int ack_retry;
	printf("ota_transport_firmware total frame %d\r\n",pkg_count);

	while (pack_current < pkg_count)
	{
		// 等待设备端请求，超时重试3次
		for (ack_retry = 0; ack_retry < 3; ack_retry++)
		{
			if(recv_ota_ack(4000, MSG_TYPE_OTA_FIRMWARE_REQ, recv_payload_data))
				break;
			printf("recv_ota_ack time out, retry %d/3\r\n", ack_retry + 1);
		}
		if (ack_retry >= 3)
		{
			return false;
		}
		// 设备端返回错误状态
		if (recv_payload_data[0] == 0)
		{
			printf("ota 固件错误 %d\r\n", (int8_t)recv_payload_data[1]);
			return false;
		}
		
		// 设备端返回的下一包序号驱动主端跳帧
		pack_current = recv_payload_data[3] * 256 + recv_payload_data[4];
		printf("recv next count %d\r\n", pack_current);
		if(pack_current >= pkg_count) // 语音端确认收到了最后一包，返回成功
		{
			printf("last frame %d %d\r\n", pack_current, pkg_count);
			return true;
		}
		printf("ota_transport_firmware %d\r\n", pack_current);
		if(!cias_ota_data_firmware(pack_current))
			return false;
		send_ota_package();
			
		usleep(10000);
	}
	return false;
}

bool ota_end()
{
	uint8_t recv_payload_data[10];
	cias_ota_data_end();
	for (int i = 0; i < 3; i++)
	{
		send_ota_package();
		if (recv_ota_ack(4000, MSG_TYPE_OTA_STATUS, recv_payload_data))
		{
			printf("\r\n**************\r\n* ota :%s  *\r\n**************\r\n", recv_payload_data[0] == OTA_STA_SUC ? "succ" : "failed");
			return true;
		}
	}
	printf("ota failed\r\n");
	return false;
}
