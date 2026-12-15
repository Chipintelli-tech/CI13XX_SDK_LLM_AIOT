/**
 * @file cias_ota_config.h
 * @brief OTA主端参考代码配置，定义协议常量、帧类型、错误码和OTA状态
 */
#ifndef __CIAS_OTA_CONFIG_H__
#define __CIAS_OTA_CONFIG_H__
#include <stdint.h>
#include <stdbool.h>
#define DEBUG_LOG 1
#define OUT_DEBUG_INFO 1

#define OTA_UART_BAUDRATE 921600		 // 默认波特率
#define OTA_PACK_LENGTH 4096			 // 每包有效数据长度，只支持4KB的约数，例如1KB, 2KB, 4KB
#define OTA_UART_UPDATE_BAUDRATE 1000000 // 固件传输波特率，最大2M，为0时不更新
#define OTA_UART_DEV_NUM 0				 // 下挂设备串口号0~2
#define OTA_UART_DEV_BAUDRATE 1000000	 // 下挂设备波特率

#define OTA_CHECK_SOFT_VER 1   // 语音端是否检查ota软件版本号。0为不检查，强制ota；1为需要检查，版本不一致才能ota
#define OTA_CHECK_HARD_VER 1   // 语音端是否检查ota硬件版本号。0为不检查，强制ota；1为需要检查，版本一致才能ota
#define OTA_CHECK_PID 1		   // 语音端是否检查ota产品编号。0为不检查，强制ota；1为需要检查，产品编号一致才能ota
#define OTA_CHECK_CHIP_TYPE 1  // 语音端是否检查ota芯片类型。0为不检查，强制ota；1为需要检查，芯片类型一致才能ota
#define OTA_CHECK_FLASH_SIZE 1 // 语音端是否检查ota固件flash大小是否一致。0为不检查，强制ota；1为需要检查，flash大小一致才能ota
#define OTA_CHECK_PART_VER 0   // 语音端是否检查ota固件分区版本号。0为不检查，强制ota；1为需要检查，分区版本号不一致才能ota

#define MSG_HEAD_HIGH 0xA5 // 帧头高字节
#define MSG_HEAD_LOW 0x0F  // 帧头低字节
#define MSG_TAIL 0xFF	   // 帧尾

// 帧类型：主端→设备端
enum
{
	MSG_TYPE_OTA_VER_PARM_SET = 0xA0,	// 版本及参数命令设置
	MSG_TYPE_OTA_FIRMWARE = 0xA1,		// 固件下发
	MSG_TYPE_OTA_END = 0xA2,			// OTA结束
	MSG_TYPE_OTA_START = 0xA3,			// OTA开始
	MSG_TYPE_OTA_RELAY_SET = 0xA4,		// 中继参数设置
	MSG_TYPE_OTA_RELAY_DOWNLINK = 0xA5, // 中继下发

	// 帧类型：设备端→主端
	MSG_TYPE_OTA_VER_PARM_SET_RSP = 0xA0, // 版本及参数命令设置响应
	MSG_TYPE_OTA_FIRMWARE_REQ = 0xA1,	  // 固件请求（含当前包号和期望包号）
	MSG_TYPE_OTA_STATUS = 0xA2,			  // OTA状态
	MSG_TYPE_OTA_RELAY_RSP = 0xA4,		  // 中继参数设置响应
	MSG_TYPE_OTA_RELAY_UPLINK = 0xA6,	  // 中继上报
};

// 错误类型
typedef enum
{
	OTA_SUCC = 0x00,			 // 正确
	OTA_ERR_SOFTVER = 0x01,		 // 软件版本号错误
	OTA_ERR_HARDWARE,			 // 硬件版本号错误
	OTA_ERR_BAUD,				 // 波特率错误
	OTA_ERR_FLASH_SIZE,			 // flash大小错误
	OTA_ERR_PID,				 // 产品编号错误
	OTA_ERR_CHIP_TYPE,			 // 芯片类型错误
	OTA_ERR_PART_CRC,			 // 分区校验错误
	OTA_ERR_PARTABLE_CRC,		 // 分区表校验错误
	OTA_ERR_HEAD_CRC,			 // 固件头信息错误
	OTA_ERR_FIRMWARE_SIZE,		 // 固件大小错误
	OTA_ERR_OTA_CODE_SIZE,		 // OTA BIN大小错误
	OTA_ERR_PARTITION_UNCHANGED, // 变化分区未升级
	OTA_ERR_PARTITION_VER,		 // 分区版本号错误
	OTA_ERR_RES,				 // 保留
} ota_err_t;

// ota原因
typedef enum
{
	OTA_FINISH = 0x00,	 // OTA完成
	OTA_HOST_REQ = 0x01, // 主端主动发起OTA
	OTA_CRC_ERR = 0x02,	 // 语音段分区校验错误
	OTA_LOAD_ERR = 0x03, // 加载usercode2失败
} ota_reason_t;

// ota状态
typedef enum
{
	OTA_STA_FAIL = 0x00,	// OTA失败
	OTA_STA_SUC = 0x01,		// OTA成功
	OTA_STA_WAITING = 0x02, // 等待OTA
	OTA_STA_CI = 0x03,		// OTA语音端
	OTA_STA_DEV = 0x04,		// OTA下挂设备中
} ota_state_t;

// 传输包解析结构，用于构造和解包OTA帧
// 使用#pragma pack(1)确保与设备端结构体内存布局一致
#pragma pack(1)
typedef struct
{
	unsigned char head0;
	unsigned char head1;
	unsigned char len0;
	unsigned char len1;
	unsigned char msg_type;
	unsigned char *data;
	unsigned char crc0;
	unsigned char crc1;
	unsigned char tail;
} cias_ota_pack_t;
#pragma pack()

/**
 * @brief 版本校验：发送版本参数，等待设备端响应
 * @return true-版本不一致允许升级，false-校验失败或版本一致
 */
bool ota_check_version();

/**
 * @brief 读取OTA固件文件，获取版本号和包数
 * @param ota_file_name OTA固件文件路径
 * @return true-成功，false-文件打开失败
 */
bool get_ota_firnware_version(char *ota_file_name);

/**
 * @brief 固件传输：等待设备端请求后发送对应包号的数据
 *
 * 支持断点续传：设备端通过FIRMWARE_REQ返回期望包号，
 * 主端跳转到对应包号发送，无需从包0开始。
 *
 * @return true-传输完成，false-传输失败
 */
bool ota_transport_firmware();

/**
 * @brief OTA启动命令
 * @param dst 0x00=升级语音端，0x01=升级下挂设备
 * @return true-设备端进入OTA状态，false-启动失败
 */
bool ota_start(uint8_t dst);

/**
 * @brief OTA结束命令，等待设备端校验结果
 * @return true-收到设备端响应，false-超时
 */
bool ota_end();

/**
 * @brief 发送当前构造好的OTA包
 */
int send_ota_package();

/**
 * @brief 等待设备端指定类型的响应
 * @param timeout_ms 超时时间（毫秒）
 * @param recv_msg_type 期望的帧类型
 * @param recv_payload_data 输出payload数据
 * @return true-收到有效响应，false-超时
 */
bool recv_ota_ack(int timeout_ms, const uint8_t recv_msg_type, uint8_t *recv_payload_data);
#endif
