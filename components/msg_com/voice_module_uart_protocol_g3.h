

#include <stdint.h>
#include <stdbool.h>
#include <string.h>


#include "ci130x_uart.h"
#include "command_info.h"
#include "sdk_default_config.h"
#include "ci_nvdata_manage.h"

#ifndef _VOICE_MODULE_UART_PROTOCOL_G3_
#define _VOICE_MODULE_UART_PROTOCOL_G3_

#if (UART_PROTOCOL_VER == 3)

#ifdef __cplusplus
extern "C"
{
#endif

// 协议相关定义

// 固定字段的大小
#define UDF_FIXFRAME0_SIZE  2
#define UDF_FIXFRAME1_SIZE  2
#define UDF_FIXFRAME2_SIZE  0
#define UDF_FIXFRAME3_SIZE  0

//funID作为功能字段使用
// 识别时为命令词ID；
// 播报时为播报ID，DOA时为角度；
// 多唤醒词切换，切换ID；
// 上电、唤醒、休眠状态等

///insert-protocol-start
#pragma pack(1)
typedef struct
{
    uint16_t frameHeader;
    uint8_t fixFrame0[UDF_FIXFRAME0_SIZE];
    uint16_t funID;
    uint8_t fixFrame1[UDF_FIXFRAME1_SIZE];
    uint16_t checkSum;
    uint8_t frameTail;
}sys_msg_com_data_t;
#pragma pack()
///insert-protocol-end

/*协议固定位置值的初始化*/

/*header*/
#define UDF_MSG_HEAD_SIZE  (2) //头的大小,结果体变化时需手动修改
#if(UDF_MSG_HEAD_SIZE == 1)
#define UDF_MSG_HEAD_LOW   (0xA5)
#define UDF_MSG_HEAD_HIGH  UDF_MSG_HEAD_LOW
#define UDF_MSG_HEAD       UDF_MSG_HEAD_LOW
#else
#define UDF_MSG_HEAD_LOW  (0xA5)
#define UDF_MSG_HEAD_HIGH (0xFC)
#define UDF_MSG_HEAD      ((UDF_MSG_HEAD_HIGH<<8)|UDF_MSG_HEAD_LOW)
#endif

/*fixframe*/
#if UDF_FIXFRAME0_SIZE
#define UDF_FIXFRAME0_INIT  {0x01, 0x02}
#endif
#if UDF_FIXFRAME1_SIZE
#define UDF_FIXFRAME1_INIT  {0x01, 0x02}
#endif
#if UDF_FIXFRAME2_SIZE
#define UDF_FIXFRAME2_INIT  {0x01, 0x02}
#endif
#if UDF_FIXFRAME3_SIZE
#define UDF_FIXFRAME3_INIT  {0x01, 0x02}
#endif

/*tail*/
#define UDF_MSG_TAIL        (0xFB)

/*checkSum* 1:1字节；2:2字节*/
#define UDF_MSG_CHECKSUM_SIZE (2)
/*check mode* 0:无校验;1:累加和；2:crc16*/
#define UDF_MSG_CHECKSUM_MODE (1)
// CHECKSUM_LST数组的长度
#define CHECKSUM_LST_LEN      (6)
// 组装需要校验的字节数组，funid 位置用0x00填充
#define CHECKSUM_LST          {0x01,0x02,0x00,0x00,0x03,0x04}
// funid 在CHECKSUM_LST数值中的启始位置(从0开始)
#define FUNID_INDEX           (2)

/*msg_data  msg_cmd:VMUP_MSG_CMD_NOTIFY_STATUS
* 如果notify_event为0，则不上报
*/
#define UDF_MSG_DATA_NOTIFY_POWERON       (0xB000)
#define UDF_MSG_DATA_NOTIFY_WAKEUPENTER   (0xB100)
#define UDF_MSG_DATA_NOTIFY_WAKEUPEXIT    (0xB200)
#define UDF_MSG_DATA_NOTIFY_PLAYSTART     (0xB300)
#define UDF_MSG_DATA_NOTIFY_PLAYEND       (0xB400)
#define UDF_MSG_DATA_ENTER_OTA            (0xB500) //进入OTA模式

//
#define UDF_MSG_DATA_BAUDRATE_CALIBRATE   (0xAA55)

// 功能控制
#define UDF_MSG_DATA_CONTROL_WAKEUPENTER  (0xC100) //进入唤醒
#define UDF_MSG_DATA_CONTROL_WAKEUPEXIT   (0xC200) //退出唤醒,进入休眠
#define UDF_MSG_DATA_CONTROL_ENABLE_ASR   (0xC300)
#define UDF_MSG_DATA_CONTROL_DISABLE_ASR  (0xC400)
#define UDF_MSG_DATA_CONTROL_SYS_RESTART  (0xC700)

void udf_receive_packet(uint8_t receive_char);
void udf_communicate_init(void);
void udf_send_notify(uint16_t notify_event);
void userapp_deal_cmd(sys_msg_com_data_t *msg);
void userapp_deal_com_msg(sys_msg_com_data_t *msg);
void udf_send_asr_result_cmd(cmd_handle_t cmd_handle, uint8_t asr_score);
cinv_item_ret_t write_ota_mcu_status(uint8_t status);

//
//云端数据协议
typedef struct 
{
    uint16_t cmd_id;               //命令词ID
    uint16_t protocol;             //协议ID
    uint8_t play_type;             //主动播报 0：被动播报；1：主动播报
}CmdProtocolTypedef;

#if USE_VPR 
typedef enum
{
    VPR_REG_SUCCESS = 0,          //声纹注册成功
    VPR_REG_ERR,                  //注册失败
    VPR_ASR_SUCCESS,              //声纹识别成功
    VPR_ASR_ERR,                  //识别失败
    VPR_STATE_MAX,              
}VPRStateEnum_t;

//声纹注册协议
typedef struct 
{ 
    uint8_t vpr_func_id;          //声纹功能id
    CmdProtocolTypedef cloudCmdProtocol;
}VPRCmdProtocolTypedef;
#endif  //USE_VGR

#if USE_WMAN_VPR
typedef enum
{
    VGR_ASR_MAN = 0,               //识别到男生
    VGR_ASR_WMAN,                  //识别到女生
    VGR_STATE_MAX,              
}VGRStateEnum_t;

//男女声纹注册据协议
typedef struct 
{ 
    uint8_t vgr_func_id;          //男生声纹识别id
    CmdProtocolTypedef cloudCmdProtocol;
}VGRCmdProtocolTypedef;
#endif  //USE_WMAN_VPR

#if USE_SED_CRY
typedef enum
{
    CRY_CHECKED_SUCCESS = 0,          //检测到事件
    CRY_STATE_MAX,              
}SedStateEnum_t;
//哭声注册据协议
typedef struct 
{ 
    uint8_t cry_func_id;            //哭声检测功能id
    CmdProtocolTypedef cloudCmdProtocol;
}SedCryCmdProtocolTypedef;
#endif
#if USE_SED_SNORE
//鼾声注册据协议
typedef enum
{
    SNORE_CHECKED_SUCCESS = 0,          //检测到事件
    SNORE_STATE_MAX,              
}SedStateEnum_t;
typedef struct 
{ 
    uint8_t snore_func_id;          //鼾声检测功能id
    CmdProtocolTypedef cloudCmdProtocol;
}SedSnoreCmdProtocolTypedef;
#endif

#if USE_GCC_DOA
typedef enum
{
    DOA_CHECKED_ANGLE_0 = 0,          //检测到0度
    DOA_CHECKED_ANGLE_10,             //检测到10度
    DOA_CHECKED_ANGLE_20,          
    DOA_CHECKED_ANGLE_30,         
    DOA_CHECKED_ANGLE_40,          
    DOA_CHECKED_ANGLE_50,         
    DOA_CHECKED_ANGLE_60, 
    DOA_CHECKED_ANGLE_70,         
    DOA_CHECKED_ANGLE_80,          
    DOA_CHECKED_ANGLE_90,         
    DOA_CHECKED_ANGLE_100, 
    DOA_CHECKED_ANGLE_110,         
    DOA_CHECKED_ANGLE_120,          
    DOA_CHECKED_ANGLE_130,         
    DOA_CHECKED_ANGLE_140, 
    DOA_CHECKED_ANGLE_150,         
    DOA_CHECKED_ANGLE_160,          
    DOA_CHECKED_ANGLE_170,         
    DOA_CHECKED_ANGLE_180,          //检测到180度
    DOA_STATE_MAX,              
}DOAStateEnum_t;
//DOA+云端数据协议
typedef struct 
{ 
    uint8_t doa_angle_id;          //角度ID
    CmdProtocolTypedef cloudCmdProtocol;
}DOACmdProtocolTypedef;
#endif


void vpr_cmd_init_call(void);
void vgr_cmd_init_call(void);
void cry_cmd_init_call(void);
void snore_cmd_init_call(void);
void doa_cmd_init_call(void);

#ifdef __cplusplus
}
#endif

#endif //#if (UART_PROTOCOL_VER == 3)

#endif

