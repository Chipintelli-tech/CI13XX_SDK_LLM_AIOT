/**
 * @file ota_config.h
 * @brief OTA升级模块配置和数据结构定义
 *
 * Flash分区布局:
 *   0x0000: bootloader (引导区)
 *   0x6000: 主分区表 (设备启动时使用)
 *   0x8000: 备份分区表 (OTA写入目标，升级完成后同步到主分区表)
 *   0xA000: user_code1 (不支持OTA)
 *   ...    : user_code2 / asr_cmd_model / dnn_model / voice / user_file
 *
 * 分区status字段含义:
 *   0xFF: 需要升级（新固件中该分区有更新）
 *   0xF0: 升级完成或无需升级
 *   Flash特性: 0xFF→0xF0可直接写（1→0），无需擦除
 */

#ifndef _CI_OTA_FUN_23LC_H_
#define _CI_OTA_FUN_23LC_H_
#include "ci130x_uart.h"
#include <stdbool.h>
#include "ci_flash_data_info.h"
#include "ci_nvdata_manage.h"
#ifdef __cplusplus
extern "C"
{
#endif
#define OTA_VERSION "V4.1.20"                  // OTA组件版本号

#define OTA_TEST 0                             // OTA测试模式
#define FILECONFIG_SPIFLASH_BAK_ADDR 0x8000    // 备份分区表地址
#define USER_CODE1_ADDR 0xA000                 // user_code1地址
#define OTA_BUFFER_COUNT 4                     // OTA接收buffer个数
#define OTA_PACK_LENGTH 4096                   // 每包有效数据长度
#define OTA_BUFFER_SIZE (OTA_PACK_LENGTH + 128) // OTA接收buffer大小
#define OTA_CHECK_LENGTH 4096                  // 校验数据长度

#define OTA_CONFIG_SIZE 200                // OTA配置区域大小
#define OTA_CONFIG_MAGIC_NUMBER 0x5A5A5A5A // OTA配置魔数
#define FRAME_ROW_COUNT 12                 // 帧配置最大行数
#define CMD_MAX_COUNT 11                   // 协议命令最大个数

// 帧字段类型编码（TLV格式 Type字节）
enum
{
    FIELD_SEQ     = 0x80, // 帧序号
    FIELD_PADDING = 0x90, // 占位符/填充
    FIELD_HEADER  = 0xA0, // 帧头
    FIELD_LENGTH  = 0xB0, // 帧长
    FIELD_TYPE    = 0xC0, // 帧类型
    FIELD_DATA    = 0xD0, // 帧数据
    FIELD_CRC     = 0xE0, // CRC
    FIELD_TAIL    = 0xF0  // 帧尾/结束符
};

// 协议命令类型
enum
{
    CMD_VERSION_PARAM_SET = 0,
    CMD_START_OTA = 1,
    CMD_FIRMWARE_REQ_RSP = 2,
    CMD_END_OTA = 3,
    CMD_RELAY_PARAM_SET = 4,
    CMD_RELAY_DOWNLINK = 5,
    CMD_OTA_STATUS = 6,
    CMD_VERSION_PARAM_SET_RSP = 7,
    CMD_FIRMWARE_REQ = 8,
    CMD_RELAY_RSP = 9,
    CMD_RELAY_UPLINK = 10,
};

#define MSG_OTA_HEAD0 0xA5 // 帧头高字节
#define MSG_OTA_HEAD1 0x0F // 帧头
#define MSG_OTA_TAIL 0xFF  // 帧尾

#define OTA_ACK_PACK_LEN 20                                          // ack buffer len
#define OTA_ACK_PACK_HEAD_LEN 5                                      // 帧头+帧长+帧类型
#define OTA_ACK_PACK_TAIL_LEN 3                                      // CRC+帧尾
#define OTA_PACK_PALOAD_HEAD_LEN 4                                   // 负载数据头长度，帧类型+帧数据+CRC+帧尾
#define OTA_ACK_PACK_VER_PARAM_LEN (OTA_PACK_PALOAD_HEAD_LEN + 5)    // 版本及参数设置响应帧长
#define OTA_ACK_PACK_FIRMWAER_REQ_LEN (OTA_PACK_PALOAD_HEAD_LEN + 5) // 固件请求帧长
#define OTA_ACK_STATUS_LEN (OTA_PACK_PALOAD_HEAD_LEN + 5)            // 状态响应帧长
#define OTA_ACK_RELAY_SET_LEN (OTA_PACK_PALOAD_HEAD_LEN + 1)         // 中继设置响应帧长
#define OTA_PACK_PALOAD_FIRMWAER_HEAD_LEN 2                          // 固件数据头长度
#define ERASE_4K (4 * 1024)                                          // 擦除4k
#define ERASE_MAX_SIZE (64 * ERASE_4K)                               // 最大擦除64*4
#define OTA_ALIGN_4(size) (((size) + 3) & ~3)                        // 4字节对齐
#define OTA_ALIGN_4K(size) (((size) + (ERASE_4K - 1)) & ~(ERASE_4K - 1)) // 4K对齐

enum
{
    REV_STATE_HEAD0 = 0x00,
    REV_STATE_HEAD1 = 0x01,
    REV_STATE_LENGTH0 = 0x02,
    REV_STATE_LENGTH1 = 0x03,
    REV_STATE_TYPE = 0x04,
    REV_STATE_CMD = 0x05,
    REV_STATE_SEQ = 0x06,
    REV_STATE_DATA = 0x07,
    REV_STATE_CKSUM0 = 0x08,
    REV_STATE_CKSUM1 = 0x09,
    REV_STATE_TAIL = 0x0a,
};

/** 分区索引，按partition_table_t中字段顺序排列 */
typedef enum
{
    UPDATA_FILECONFIG_BAK = 0x00, // 备份分区表
    UPDATA_USER_CODE1,            // user_code1（不支持OTA升级）
    UPDATA_USER_CODE2,            // user_code2（主程序）
    UPDATA_ASR,                   // asr_cmd_model（语音命令模型）
    UPDATA_DNN,                   // dnn_model（深度神经网络模型）
    UPDATA_VOICE,                 // voice（语音提示音）
    UPDATA_USER_FILE,             // user_file（用户文件）
    UPDATA_OVER_FLOW,             // 越界标记
} ota_partition_index_t;

/**
 * 断点续传NV存储结构
 * 仅保存pkt_data_size（无法从分区表推导），next_request_pkg在启动时从分区表计算
 */
typedef struct
{
    uint16_t pkt_data_size;     // 单包固件数据大小（0=无断点）
    uint8_t  partition_in_file; // 固件文件中包含的分区位图（续传时已升级分区status变0xF0，需从NV恢复）
} ota_resume_info_t;

/** 分区备份NV存储结构 */
typedef struct
{
    uint32_t backup_addr; // 备份起始地址（0=无效）
} ota_wakeup_backup_t;

/** 进入OTA模式的原因 */
typedef enum
{
    OTA_FINISH = 0x00,   // OTA已完成，无需升级
    OTA_HOST_REQ = 0x01, // 主端主动发起OTA
    OTA_CRC_ERR = 0x02,  // 主备分区表均损坏，必须升级才能运行
    OTA_LOAD_ERR = 0x03, // 加载usercode2失败
    OTA_PARTATION = 0x04, // 部分分区升级完成，需继续升级剩余分区
} ota_reason_t;

/** OTA状态（写入NV，用于断电恢复判断） */
typedef enum
{
    OTA_STA_FAIL = 0x00,    // OTA失败
    OTA_STA_SUC = 0x01,     // OTA成功
    OTA_STA_WAITING = 0x02, // 等待OTA数据
    OTA_STA_CI = 0x03,      // CI语音端OTA进行中
    OTA_STA_DEV = 0x04,     // 下挂设备OTA进行中
    OTA_STA_ENTER = 0x05,   // 主端请求进入OTA
    OTA_STA_PART = 0x06,    // 部分升级完成
    OTA_STA_WAKEUP = 0x07,  // 唤醒词升级进行中
} ota_state_t;

/** OTA错误码，0为成功，其他为各类错误 */
typedef enum
{
    OTA_SUCC = 0x00,             // 成功
    OTA_ERR_SOFTVER = 0x01,      // 软件版本号错误
    OTA_ERR_HARDWARE,            // 硬件版本号错误
    OTA_ERR_BAUD,                // 波特率错误
    OTA_ERR_FLASH_SIZE,          // flash大小错误
    OTA_ERR_PID,                 // 产品编号错误
    OTA_ERR_CHIP_TYPE,           // 芯片类型错误
    OTA_ERR_PART_CRC,            // 分区校验错误
    OTA_ERR_PARTABLE_CRC,        // 分区表校验错误
    OTA_ERR_HEAD_CRC,            // 固件头信息错误
    OTA_ERR_FIRMWARE_SIZE,       // 固件大小错误
    OTA_ERR_OTA_CODE_SIZE,       // OTA BIN大小错误
    OTA_ERR_PARTITION_UNCHANGED, // 变化分区未升级
    OTA_ERR_PARTITION_VER,       // 分区版本号错误
    OTA_ERR_TIME_OUT,            // 超时
    OTA_ERR_BACKUP_FAIL,         // 备份失败
    OTA_ERR_CONFIG_MAGIC,        // 配置魔数错误
    OTA_ERR_CONFIG_LENGTH,       // 配置有效长度错误
    OTA_ERR_CONFIG_CRC,          // 配置CRC校验错误
    OTA_ERR_CONFIG_MALLOC,       // 配置内存分配失败
    OTA_ERR_RES,                 // 保留
} ota_err_t;

// 帧类型
enum
{
    MSG_TYPE_OTA_VER_PARM_SET = 0xA0,   // 版本及参数命令设置 host-》ci
    MSG_TYPE_OTA_FIRMWARE = 0xA1,       // 固件下发 host-》ci
    MSG_TYPE_OTA_END = 0xA2,            // OTA结束 host-》ci
    MSG_TYPE_OTA_START = 0xA3,          // OTA开始 host-》ci
    MSG_TYPE_OTA_RELAY_SET = 0xA4,      // 中继参数设置 host-》ci
    MSG_TYPE_OTA_RELAY_DOWNLINK = 0xA5, // 中继下发 host-》dev

    MSG_TYPE_OTA_VER_PARM_SET_RSP = 0xA0, // 版本及参数命令设置响应 ci-》host
    MSG_TYPE_OTA_FIRMWARE_REQ = 0xA1,     // 固件请求 ci-》host
    MSG_TYPE_OTA_STATUS = 0xA2,           // OTA状态 ci-》host
    MSG_TYPE_OTA_RELAY_RSP = 0xA4,        // 中继参数设置响应 ci-》host
    MSG_TYPE_OTA_RELAY_UPLINK = 0xA6,     // 中继上报 dev-》host
};

#pragma pack(1)
//串口接收到的数据结构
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

/** 单个分区信息（与partition_table_t中字段一一对应，packed确保1字节对齐） */
typedef struct
{
    uint32_t version;  // 分区版本号
    uint32_t addr;     // 分区Flash偏移地址
    uint32_t size;     // 分区固件大小
    uint32_t crc;      // 分区CRC16-CCITT校验值
    uint8_t status;    // 0xFF=需升级, 0xF0=已完成
} single_partition_t;

/** 备份头条目：id(1B) + size(4B) + crc(2B) + res(1B) = 8B */
typedef struct
{
    uint8_t id;    // 分区索引，0=code1, 1=code2, 2=asr, 3=dnn, 4=voice, 5=userfile
    uint32_t size; // 分区大小（小端）
    uint16_t crc;  // CRC16-CCITT（小端）
    uint8_t res;   // 保留
} backup_entry_t;

/** 备份头："ota"(3B) + count(1B) + entries[6](各8B)，总长 4+cnt*8 */
typedef struct
{
    uint8_t magic[3]; // "ota"
    uint8_t count;
    backup_entry_t entries[6];
} backup_header_t;



typedef struct
{
    uint16_t usercode_num;   // 总的bin文件个数
    uint16_t usercode0_id;   // 第一个bin文件的id
    uint32_t usercode0_addr; // 第一个bin文件的偏移地址
    uint32_t usercode0_size; // 第一个bin文件的大小
    uint16_t usercode1_id;   // 第二个bin文件的id
    uint32_t usercode1_addr; // 第二个bin文件的偏移地址
    uint32_t usercode1_size; // 第二个bin文件的大小
} usercode_header_t;

typedef struct
{
    char flag[8];
    unsigned long load_addr;
    unsigned long run_addr;
} load_info_v1_t;

typedef struct
{
    char flag[8];
    uint32_t load_type;
    uint32_t load_addr;
    uint32_t run_addr;

    struct
    {
        uint32_t itcm_en;
        uint32_t stcm_en;
    } tcm_info;

    struct
    {
        uint32_t icache_en;
        uint32_t icache_start_addr;
        uint32_t icache_end_addr;
        uint32_t icache_alias_addr;
        uint32_t scache_en;
        uint32_t scache_start_addr;
        uint32_t scache_end_addr;
        uint32_t scache_alias_addr;
    } cache_info;
} load_info_v2_t;

// OTA配置头部结构（与PC工具对应）
#pragma pack(1)
typedef struct
{
    uint32_t magic_number;           // 魔数 0x5A5A5A5A
    uint16_t crc16;                  // CRC16 校验 (覆盖魔数之后到末尾)
    uint16_t effective_data_length;  // 有效数据长度
    uint8_t ota_uart_port;           // OTA 串口号
    uint32_t ota_default_baud;       // OTA 默认波特率
    uint8_t chip_name[9];            // 芯片型号
    uint8_t protocol_convert_enable; // 协议转换开启
    uint8_t protocol_endian;         // 协议大小端 (0=大端, 1=小端)
    uint8_t data_length_padding;     // 数据长度补充
} updater_header_t;
#pragma pack()

// 单行帧字段配置
#pragma pack(1)
typedef struct
{
    uint8_t type;   // FrameFieldType: 0x90~0xF0
    uint8_t length; // 字段长度 0~16
    uint8_t content[16]; // 字段内容
} frame_row_config_t;
#pragma pack()

// 帧结构配置
#pragma pack(1)
typedef struct
{
    frame_row_config_t rows[FRAME_ROW_COUNT];
} visual_frame_config_t;
#pragma pack()

// OTA协议转换配置
#pragma pack(1)
typedef struct
{
    updater_header_t header;           // 配置头部
    visual_frame_config_t frame_config; // 帧格式配置
    uint8_t frame_type_convert_enable;  // 帧类型转换开启
    uint8_t frame_type_length;          // 帧类型长度
    uint16_t data_offset;               // 数据字段偏移量（初始化时计算）
    uint8_t protocol_commands[CMD_MAX_COUNT][16]; // 协议命令映射（最大支持16字节/命令）
} ota_protocol_convert_config_t;
#pragma pack()

// 帧解析状态（用于用户协议接收状态机）
typedef enum
{
    USER_REV_STATE_HEADER = 0x00,
    USER_REV_STATE_LENGTH,
    USER_REV_STATE_DATA,
    USER_REV_STATE_DONE,
} user_rev_state_t;

/**
 * OTA运行时状态（全局变量g_ota_status）
 * 贯穿整个OTA流程，记录校验配置、分区使能、写入进度、断点信息等
 */
typedef struct
{
    /* ---- 版本校验配置（由MSG_TYPE_OTA_VER_PARM_SET设置） ---- */
    bool enable_check_soft_ver;         // 是否检查软件版本号（相同则拒绝）
    bool enable_check_hard_ver;         // 是否检查硬件版本号
    bool enable_check_pid;              // 是否检查产品编号
    bool enable_check_chip_type;        // 是否检查芯片类型
    bool enable_check_flash_size;       // 是否检查Flash布局
    bool enable_check_part_ver;         // 是否检查分区版本号

    /* ---- 分区使能（由check_ota_new_partition_table或init_ota_partition_from_status设置） ---- */
    uint8_t ota_partition_table_enable; // 1=当前写入目标是备份分区表
    uint8_t ota_user_code1_enable;      // user_code1不支持OTA，始终为0
    uint8_t ota_user_code2_enable;      // 1=user_code2分区需要升级
    uint8_t ota_asr_enable;             // 1=asr分区需要升级
    uint8_t ota_dnn_enable;             // 1=dnn分区需要升级
    uint8_t ota_voice_enable;           // 1=voice分区需要升级
    uint8_t ota_user_file_enable;       // 1=user_file分区需要升级

    /* ---- 当前分区写入进度 ---- */
    uint32_t recv_size;                 // 当前分区已接收字节数
    uint32_t offset;                    // 当前分区Flash地址
    uint32_t size;                      // 当前分区固件实际大小
    uint32_t crc;                       // 当前分区期望CRC值
    uint32_t pack_size;                 // 当前分区打包大小

    /* ---- OTA状态 ---- */
    ota_state_t ota_state;              // OTA当前状态
    ota_reason_t ota_reason;            // 进入OTA的原因

    /* ---- 串口配置 ---- */
    UART_BaudRate ota_uart_baud;        // OTA通信波特率（0=使用默认）
    uint8_t dev_uart_num;               // 下挂设备串口号
    UART_BaudRate dev_uart_baud;        // 下挂设备波特率

    /* ---- 协议转换配置（从Flash加载） ---- */
    uint8_t protocol_convert_enable;    // 协议转换是否开启
    uint32_t protocol_uart_port;        // 协议转换串口地址
    UART_BaudRate protocol_uart_baud;   // 协议转换波特率

    /* ---- 其他状态 ---- */

    uint8_t partition_in_file;          // 位图: bit i=1 表示分区i的数据在固件文件中（用于部分分区打包跳包计算）
    uint16_t pkt_data_size;             // 单包固件数据大小（收到首包后确定，0=未确定）
    uint16_t next_request_pkg;          // 下次请求的包序号（非顺序跳包时使用，0=顺序请求）
    uint16_t pkt_skip_bytes;            // 跳包时当前包开头需跳过的字节数（固件流偏移未对齐时）
    uint8_t combined_header_parsed;     // 唤醒词模式: 备份格式头是否已解析
} ota_status_t;
#pragma pack()

//NV读写
cinv_item_ret_t init_ota_mcu_status(uint8_t *flag);
cinv_item_ret_t write_ota_mcu_status(uint8_t status);
//flash读写
int32_t post_ota_write_flash(char *buf, uint32_t addr, uint32_t size);
int32_t post_ota_erase_flash(uint32_t addr, uint32_t size);
int32_t post_ota_read_flash(char *buf, uint32_t addr, uint32_t size);
//buffer池操作
uint8_t *get_free_buffer();
void submit_packet_buffer(cias_ota_pack_t *buffer);
//ota流程
uint8_t check_ota_finish();
uint8_t check_ota_version(uint8_t *version, uint8_t *version_local);
void get_ota_soft_version(uint8_t *version);
void ota_main_task(void *pvParameter);
void init_ota_partition_status(void);
uint8_t init_ota_partition_from_status(void);
void set_ota_next_partition(void);
void check_ota_resume_partitions(void);
uint8_t write_ota_data(const uint8_t *buffer, const uint32_t size);
uint8_t updata_partition_table(ota_err_t result);
uint16_t get_ota_pack_payload_len(cias_ota_pack_t *ota_pack);
uint8_t *get_partition_enable(int index);
void save_ota_resume_info(void);
void load_ota_resume_info(ota_resume_info_t *info);
void clear_ota_resume_info(void);
//分区备份
uint8_t backup_partitions(partition_table_t *pt);
bool load_ota_wakeup_backup(ota_wakeup_backup_t *info);
bool verify_backup_partition(uint8_t partition_id);
bool check_all_backup_valid(void);
//唤醒词升级
bool init_ota_combined_mode(void);
uint8_t update_backup_pt_from_header(backup_header_t *hdr);
//串口发送
int vmup_port_hw_ota_init(UART_BaudRate baud);
int vmup_port_hw_ota_relay_init(uint32_t addr, UART_BaudRate baud);
int vmup_send_ota_packet_to_dev(cias_ota_pack_t * msg);
int vmup_send_ota_packet_to_host(cias_ota_pack_t * msg);
//程序加载
void jump_to(unsigned int addr);
uint32_t load_user_code2();

#ifdef __cplusplus
}
#endif

#endif
