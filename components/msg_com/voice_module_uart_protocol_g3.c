


#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"

#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include "sdk_default_config.h"
#include "voice_module_uart_protocol_g3.h"
#include "system_msg_deal.h"
#include "command_info.h"
#include "ci130x_spiflash.h"
#include "ci130x_dpmu.h"
#include "prompt_player.h"
#if SIMPLE_AUDIO_PLAYER_ENABLE
#include "simple_audio_player.h"
#else
#include "audio_play_api.h"
#endif
// #include "flash_rw_process.h"
#include "asr_api.h"
#include "crc.h"
#include <string.h>
#include <stdlib.h>
#include "romlib_runtime.h"
#include "flash_manage_outside_port.h"
#include "baudrate_calibrate.h"
#include "user_config.h"
#include "ci_nvdata_manage.h"
#if USE_IR_ENABLE
#include "ir_test_protocol.h"
extern int eut_state;
#endif
#if (UART_PROTOCOL_VER == 3)

#define TIMEOUT_ONE_PACKET_INTERVAL (1000)/*ms, in this code, it should be bigger than portTICK_PERIOD_MS */
#define MAX_DATA_RECEIVE_PER_PACKET (80)/*???*/


extern void set_state_enter_wakeup(uint32_t exit_wakup_ms);

// 需要用代码进行书写
#if UDF_FIXFRAME0_SIZE
static uint8_t fixFrame0[UDF_FIXFRAME0_SIZE] = UDF_FIXFRAME0_INIT;
#endif
#if UDF_FIXFRAME1_SIZE
static uint8_t fixFrame1[UDF_FIXFRAME1_SIZE] = UDF_FIXFRAME1_INIT;
#endif
#if UDF_FIXFRAME2_SIZE
static uint8_t fixFrame2[UDF_FIXFRAME2_SIZE] = UDF_FIXFRAME2_INIT;
#endif
#if UDF_FIXFRAME3_SIZE
static uint8_t fixFrame3[UDF_FIXFRAME3_SIZE] = UDF_FIXFRAME3_INIT;
#endif
static uint8_t checkSum_lst[CHECKSUM_LST_LEN] = CHECKSUM_LST;
static uint16_t cmdID_index = FUNID_INDEX;

/********************************************************************
                     port function
********************************************************************/
static SemaphoreHandle_t send_packet_mutex;

#define log_debug(fmt, args...) do{}while(0)
#if USE_STD_PRINTF
#define log_info printf
#define log_error printf
#else
#define log_info _printf
#define log_error _printf
#endif
#define cinv_assert(x) do{}while(0)

static uint16_t baud_sync_req;

void udf_port_mutex_creat(void)
{
    send_packet_mutex = xSemaphoreCreateMutex();

    if (NULL == send_packet_mutex) 
    {
        log_error("%s, error\n",__func__);
    }
    log_debug("%s\n",__func__);
}


static void udf_port_mutex_take(void)
{
    if (taskSCHEDULER_RUNNING == xTaskGetSchedulerState()) 
    {
        if (xSemaphoreTake(send_packet_mutex, portMAX_DELAY) == pdFALSE)
        {
            log_error("%s, error\n",__func__);
        }
        log_debug("%s\n",__func__);
    }
}


static void udf_port_mutex_give(void)
{
    if (taskSCHEDULER_RUNNING == xTaskGetSchedulerState()) 
    {
        if (xSemaphoreGive(send_packet_mutex) == pdFALSE) 
        {
            log_error("%s, error\n",__func__);
        }
        log_debug("%s\n",__func__);
    }
}

int udf_port_send_packet_rev_msg(sys_msg_com_data_t *msg)
{
    sys_msg_t send_msg;
    BaseType_t xResult;
    BaseType_t xHigherPriorityTaskWoken = pdFALSE;

    send_msg.msg_type = SYS_MSG_TYPE_COM;
    if(sizeof(sys_msg_com_data_t) > sizeof(send_msg.msg_data))
    {
        CI_ASSERT(0,"\n");
    }                             
    MASK_ROM_LIB_FUNC->newlibcfunc.memcpy_p((uint8_t *)(&send_msg.msg_data), msg, sizeof(sys_msg_com_data_t));
    
    xResult = send_msg_to_sys_task(&send_msg,&xHigherPriorityTaskWoken);

    if((xResult != pdFAIL)&&(pdTRUE == xHigherPriorityTaskWoken))
    {
        portYIELD_FROM_ISR(xHigherPriorityTaskWoken);
    }
    return xHigherPriorityTaskWoken;
}

TickType_t last_time;
static bool udf_port_timeout_one_packet(void)
{
    TickType_t now_time;
    TickType_t timeout;
    
    now_time = xTaskGetTickCountFromISR();

    timeout = (now_time - last_time);/*uint type, so overflow just used - */

    last_time = now_time;

    if(timeout > TIMEOUT_ONE_PACKET_INTERVAL/portTICK_PERIOD_MS) /*also as timeout = timeout*portTICK_PERIOD_MS;*/
    {
        return true;
    }
    else
    {
        return false;
    }
}

static void udf_update_check_lst(uint8_t *checklst, uint8_t *checkSum_lst,uint16_t cmdID, uint32_t cmdID_index)
{
    memcpy(checklst,checkSum_lst,sizeof(checkSum_lst));
    if(cmdID_index < 0)return;
    uint8_t *p = (uint8_t *)&cmdID;
    for(int i = 0; i < 2; i++)
    {
        checklst[i+cmdID_index] = p[i];
    }
}

static uint16_t udf_calc_sum8(uint8_t *checkSum_lst)
{
    uint32_t i;
    uint32_t length = sizeof(checkSum_lst);
    uint16_t chk_sum = 0;
    for(i=0; i<length; i++)
    {
        chk_sum += checkSum_lst[i];
    }
    return chk_sum;
}
static uint16_t udf_crc16_sum8(uint8_t * data)
{
    uint16_t length = sizeof(data);
    uint16_t chk_sum = crc16_ccitt(0, data, length);
    return chk_sum;
}

static uint16_t udf_check_sum(uint8_t *checkSum_lst)
{
    uint16_t chk_sum = 0;
    #if(UDF_MSG_CHECKSUM_MODE == 1)
    chk_sum = udf_calc_sum8(checkSum_lst);
    #elif(UDF_MSG_CHECKSUM_MODE == 2)
    chk_sum = udf_crc16_sum8(checkSum_lst);
    #endif
    return chk_sum;
}

static int udf_port_send_char(uint8_t ch)
{
    UartPollingSenddata((UART_TypeDef *)UART_PROTOCOL_NUMBER, ch);
    return RETURN_OK;
}

static void udf_uart_irq_handler(void)
{
    /*发送数据*/
    if (((UART_TypeDef*)UART_PROTOCOL_NUMBER)->UARTMIS & (1UL << UART_TXInt))
    {
        UART_IntClear((UART_TypeDef*)UART_PROTOCOL_NUMBER,UART_TXInt);
    }
    /*接受数据*/
    if (((UART_TypeDef*)UART_PROTOCOL_NUMBER)->UARTMIS & (1UL << UART_RXInt))
    {
        //here FIFO DATA must be read out
        udf_receive_packet(UART_RXDATA((UART_TypeDef*)UART_PROTOCOL_NUMBER));
        UART_IntClear((UART_TypeDef*)UART_PROTOCOL_NUMBER,UART_RXInt);
    }

    UART_IntClear((UART_TypeDef*)UART_PROTOCOL_NUMBER,UART_AllInt);
}


static int udf_port_hw_init(void)
{
#if HAL_UART0_BASE == UART_PROTOCOL_NUMBER
    __eclic_irq_set_vector(UART0_IRQn, (int32_t)udf_uart_irq_handler);
#elif (HAL_UART1_BASE == UART_PROTOCOL_NUMBER)
    __eclic_irq_set_vector(UART1_IRQn, (int32_t)udf_uart_irq_handler);
#else
    __eclic_irq_set_vector(UART2_IRQn, (int32_t)udf_uart_irq_handler);
#endif
    UARTInterruptConfig((UART_TypeDef *)UART_PROTOCOL_NUMBER, UART_PROTOCOL_BAUDRATE);
    return RETURN_OK;
}

/********************************************************************
                     receive function
********************************************************************/
/*receive use state machine method, so two char can arrive different time*/
typedef enum 
{
    REV_STATE_HEAD0   = 0x00,
    REV_STATE_HEAD1   = 0x01,
    REV_STATE_DATA    = 0x02,
    REV_STATE_CKSUM0  = 0x03,
    REV_STATE_CKSUM1  = 0x04,
    REV_STATE_TAIL    = 0x05,
}udf_receive_state_t;

sys_msg_com_data_t recever_packet;
uint8_t recv_msg[sizeof(sys_msg_com_data_t)] = {0};
static uint8_t rev_state = REV_STATE_HEAD0;
static uint16_t length0 = 0, length1 = 0;
static uint16_t chk_sum0 = 0, chk_sum1 = 0;
static uint16_t data_rev_count = 0;


void udf_receive_packet(uint8_t receive_char)
{
    if(true == udf_port_timeout_one_packet())
    {
        rev_state = REV_STATE_HEAD0;
        memset(recv_msg, 0, sizeof(recv_msg));
        data_rev_count = 0;
    }
    switch(rev_state)
    {
        case REV_STATE_HEAD0:
            if(UDF_MSG_HEAD_LOW == receive_char)
            {
                #if(UDF_MSG_HEAD_SIZE == 1)
                rev_state = REV_STATE_DATA;
                #else
                rev_state = REV_STATE_HEAD1;
                #endif
                recv_msg[data_rev_count++] = receive_char;
            }
            else
            {
                rev_state = REV_STATE_HEAD0;
            }
            break;
        case REV_STATE_HEAD1:
            if(UDF_MSG_HEAD_HIGH == receive_char)
            {
                rev_state = REV_STATE_DATA;
                recv_msg[data_rev_count++] = receive_char;
            }
            else
            {
                // 如果收到的是低位头，重新开始
                if(UDF_MSG_HEAD_LOW == receive_char)
                {
                    rev_state = REV_STATE_HEAD1;
                    memset(recv_msg, 0, sizeof(recv_msg));
                    data_rev_count = 0;
                    recv_msg[data_rev_count++] = receive_char;
                }
                else
                {
                    rev_state = REV_STATE_HEAD0;
                    memset(recv_msg, 0, sizeof(recv_msg));
                    data_rev_count = 0;
                }
            }
            break;
        case REV_STATE_DATA:
            recv_msg[data_rev_count++] = receive_char;
            if(data_rev_count == sizeof(sys_msg_com_data_t) - 1)
            {
                rev_state = REV_STATE_TAIL;
            }
            break;
        case REV_STATE_TAIL:
            if(receive_char == UDF_MSG_TAIL)/*receive ok*/
            {
                /*recever_packet->tail = receive_char; just used as judgement*/
                recv_msg[data_rev_count++] = receive_char;
                memcpy(&recever_packet, recv_msg, sizeof(sys_msg_com_data_t));
                udf_port_send_packet_rev_msg(&recever_packet);
            }
            rev_state = REV_STATE_HEAD0;
            memset(recv_msg,0,sizeof(sys_msg_com_data_t));
            data_rev_count = 0;
            break;
        default:
            rev_state = REV_STATE_HEAD0;
            memset(recv_msg,0,sizeof(sys_msg_com_data_t));
            data_rev_count = 0;
            break;
    }
}


/********************************************************************
                     send function
********************************************************************/
static int udf_send_packet(sys_msg_com_data_t * msg)
{
    uint16_t chk_sum;
    uint8_t *buf = (uint8_t*)msg;
    int i;
    
    if(msg == NULL)
    {
        return RETURN_ERR;
    }
    
    udf_port_mutex_take();
    for(i = 0;i < sizeof(sys_msg_com_data_t); i++)
    {
        udf_port_send_char(buf[i]);
    }

    udf_port_mutex_give();

    return RETURN_OK;
}


#if UART_BAUDRATE_CALIBRATE
void send_baudrate_sync_req(void)
{
    sys_msg_com_data_t msg;
    uint8_t checklst[CHECKSUM_LST_LEN] = {0};
    uint16_t chksum = 0;

    msg.frameHeader = UDF_MSG_HEAD;
    msg.funID = baud_sync_req;
    #if UDF_FIXFRAME0_SIZE
    memcpy(msg.fixFrame0, fixFrame0, sizeof(fixFrame0));
    #endif
    #if UDF_FIXFRAME1_SIZE
    memcpy(msg.fixFrame1, fixFrame1, sizeof(fixFrame1));
    #endif
    #if UDF_FIXFRAME2_SIZE
    memcpy(msg.fixFrame2, fixFrame2, sizeof(fixFrame2));
    #endif
    #if UDF_FIXFRAME3_SIZE
    memcpy(msg.fixFrame3, fixFrame3, sizeof(fixFrame3));
    #endif
    #if(UDF_MSG_CHECKSUM_MODE)
    udf_update_check_lst(checklst,checkSum_lst,msg.funID,cmdID_index);
    chksum = udf_check_sum(checklst);
    #if(UDF_MSG_CHECKSUM_SIZE == 1)
    msg.checkSum = chksum & 0xFF;
    #elif(UDF_MSG_CHECKSUM_SIZE == 2)
    msg.checkSum = chksum;
    #else
    #endif
    #endif
    msg.frameTail = UDF_MSG_TAIL;
    udf_send_packet(&msg);
}
#endif


void udf_communicate_init(void)
{
    udf_port_hw_init();
    udf_port_mutex_creat();

    #if UART_BAUDRATE_CALIBRATE
    cmd_handle_t cmd_handle = cmd_info_find_command_by_string("<baud_sync_req>");
    baud_sync_req = cmd_info_get_command_id(cmd_handle);
    ci_loginfo(CI_LOG_INFO, "baud_sync_req:%08x\n", baud_sync_req);

    baudrate_calibrate_init(UART_PROTOCOL_NUMBER, UART_PROTOCOL_BAUDRATE, send_baudrate_sync_req);          // 初始化波特率校准
    #endif
}

/*
* 如果notify_event为0，则不发送notify
*/ 
void udf_send_notify(uint16_t notify_event)
{
    if(!notify_event)return;
    sys_msg_com_data_t msg;
    uint8_t checklst[CHECKSUM_LST_LEN] = {0};
    uint16_t chksum = 0;
    
    msg.frameHeader = UDF_MSG_HEAD;
    msg.funID = notify_event;
    #if UDF_FIXFRAME0_SIZE
    memcpy(msg.fixFrame0, fixFrame0, sizeof(fixFrame0));
    #endif
    #if UDF_FIXFRAME1_SIZE
    memcpy(msg.fixFrame1, fixFrame1, sizeof(fixFrame1));
    #endif
    #if UDF_FIXFRAME2_SIZE
    memcpy(msg.fixFrame2, fixFrame2, sizeof(fixFrame2));
    #endif
    #if UDF_FIXFRAME3_SIZE
    memcpy(msg.fixFrame3, fixFrame3, sizeof(fixFrame3));
    #endif
    #if(UDF_MSG_CHECKSUM_MODE)
    udf_update_check_lst(checklst,checkSum_lst,msg.funID,cmdID_index);
    chksum = udf_check_sum(checklst);
    #if(UDF_MSG_CHECKSUM_SIZE == 1)
    msg.checkSum = chksum & 0xFF;
    #elif(UDF_MSG_CHECKSUM_SIZE == 2)
    msg.checkSum = chksum;
    #else
    #endif
    #endif
    msg.frameTail = UDF_MSG_TAIL;
    udf_send_packet(&msg);
}


void udf_send_asr_result_cmd(cmd_handle_t cmd_handle, uint8_t asr_score)
{
    sys_msg_com_data_t msg;
    uint8_t checklst[CHECKSUM_LST_LEN] = {0};
    uint16_t chksum = 0;

    msg.frameHeader = UDF_MSG_HEAD;
    msg.funID = cmd_info_get_command_id(cmd_handle);
    #if UDF_FIXFRAME0_SIZE
    memcpy(msg.fixFrame0, fixFrame0, sizeof(fixFrame0));
    #endif
    #if UDF_FIXFRAME1_SIZE
    memcpy(msg.fixFrame1, fixFrame1, sizeof(fixFrame1));
    #endif
    #if UDF_FIXFRAME2_SIZE
    memcpy(msg.fixFrame2, fixFrame2, sizeof(fixFrame2));
    #endif
    #if UDF_FIXFRAME3_SIZE
    memcpy(msg.fixFrame3, fixFrame3, sizeof(fixFrame3));
    #endif
    #if(UDF_MSG_CHECKSUM_MODE)
    udf_update_check_lst(checklst,checkSum_lst,msg.funID,cmdID_index);
    chksum = udf_check_sum(checklst);
    #if(UDF_MSG_CHECKSUM_SIZE == 1)
    msg.checkSum = chksum & 0xFF;
    #elif(UDF_MSG_CHECKSUM_SIZE == 2)
    msg.checkSum = chksum;
    #else
    #endif
    #endif
    msg.frameTail = UDF_MSG_TAIL;
    udf_send_packet(&msg);
}

/********************************************************************
                     user add function
********************************************************************/

void play_voice_callback(cmd_handle_t cmd_handle)
{
    udf_send_notify(UDF_MSG_DATA_NOTIFY_PLAYEND);
}

void userapp_deal_cmd(sys_msg_com_data_t *msg)
{
    switch(msg->funID)
    {
        case UDF_MSG_DATA_NOTIFY_PLAYEND:
         break;
        #if CI_OTA_ENABLE
        case UDF_MSG_DATA_ENTER_OTA:
            /*OTA固件只做解保护, 应用侧需在复位进OTA前先解开flash写保护*/
            if(0 == post_flash_protect(DISABLE))
            {
                mprintf("Enter ota mode\r\n");
                write_ota_mcu_status(0x05);      /* OTA_STA_ENTER: 主端请求进入OTA, OTA固件只识别该值 */
                vTaskDelay(pdMS_TO_TICKS(20));
                dpmu_software_reset_system_config();
            }
            else
            {
                mprintf("release flash protect timeout,please retry\r\n");
            }
            break;
        #endif
        default:
            break;
    }
}

//根据ID的范围来分类处理
void userapp_deal_com_msg(sys_msg_com_data_t *msg)
{    
    switch(msg->funID)
    {
        case UDF_MSG_DATA_NOTIFY_PLAYSTART:
            play_voice_callback(cmd_info_find_command_by_id(msg->funID));
            break;
        case UDF_MSG_DATA_NOTIFY_WAKEUPEXIT:
            udf_send_notify(UDF_MSG_DATA_NOTIFY_WAKEUPEXIT);
            break;
        #if UART_BAUDRATE_CALIBRATE
        case UDF_MSG_DATA_BAUDRATE_CALIBRATE:
            baudrate_calibrate_set_ack();
            break;
        #endif
        case UDF_MSG_DATA_CONTROL_WAKEUPENTER:
            if(SYS_STATE_UNWAKEUP == get_wakeup_state())
            {
                enter_wakeup_deal(EXIT_WAKEUP_TIME ,INVALID_HANDLE);
            }
            break;
        case UDF_MSG_DATA_CONTROL_WAKEUPEXIT:
            if(SYS_STATE_WAKEUP == get_wakeup_state())
            {
                exit_wakeup_deal(0);
            }
            break;
        case UDF_MSG_DATA_CONTROL_ENABLE_ASR:
            resume_asr();
            break;
        case UDF_MSG_DATA_CONTROL_DISABLE_ASR:
            pause_asr(1, 1);
            break;
        case UDF_MSG_DATA_CONTROL_SYS_RESTART:
            dpmu_software_reset_system_config();
            break;
        #if CI_OTA_ENABLE
        case UDF_MSG_DATA_ENTER_OTA:
            /* g3 的 UDF 命令统一由本函数分发, userapp_deal_cmd 没有其它调用点, 在此接入 */
            userapp_deal_cmd(msg);
            break;
        #endif
        default:
            break;
    }
    com_msg_process(msg);
}

#if USE_VPR  
VPRCmdProtocolTypedef gVPRCmdProtocol[MAX_VP_TEMPLATE_NUM][VPR_STATE_MAX] = {0};
void vpr_cmd_param_init(const VPRCmdProtocolTypedef **pVPRCmdProtocol)
{
    memcpy((void *)gVPRCmdProtocol, (void **)pVPRCmdProtocol, sizeof(VPRCmdProtocolTypedef)*MAX_VP_TEMPLATE_NUM*VPR_STATE_MAX);
}
void vpr_cmd_init_call(void)
{
    VPRCmdProtocolTypedef mVPRCmdProtocol[MAX_VP_TEMPLATE_NUM][VPR_STATE_MAX] = {
    ///tag-insert-voiceprint-protocol-pos-20
    //voiceprint_protocol_function
    {
        {VPR_REG_SUCCESS, {110, 0xAF0A,1}},     //注册成功
        {VPR_REG_ERR,     {109, 0xAF1A,1}},     //注册失败
        {VPR_ASR_SUCCESS, {107, 0xAF2A,1}},     //识别成功
        {VPR_ASR_ERR,     {1,   0xAF3A,1}},     //识别失败
    },

    {
        {VPR_REG_SUCCESS, {110, 0xAF0B, 1}},     //注册成功
        {VPR_REG_ERR,     {109, 0xAF1B, 1}},     //注册失败
        {VPR_ASR_SUCCESS, {107, 0xAF2B, 1}},     //识别成功
        {VPR_ASR_ERR,     {1,   0xAF3B, 1}},     //识别失败
    },

    {
        {VPR_REG_SUCCESS, {110, 0xAF0C, 1}},     //注册成功
        {VPR_REG_ERR,     {109, 0xAF1C, 1}},     //注册失败
        {VPR_ASR_SUCCESS, {107, 0xAF2C, 1}},     //识别成功
        {VPR_ASR_ERR,     {1,   0xAF3C, 1}},     //识别失败
    },
    };
    vpr_cmd_param_init(mVPRCmdProtocol);
}
#endif   //USE_VPR

#if USE_WMAN_VPR  
VGRCmdProtocolTypedef gVGRCmdProtocol[VGR_STATE_MAX] = {0};
void vgr_cmd_param_init(const VGRCmdProtocolTypedef *pVGRCmdProtocol)
{
    memcpy((void *)gVGRCmdProtocol, (void *)pVGRCmdProtocol, sizeof(VGRCmdProtocolTypedef)*VGR_STATE_MAX);
}
void vgr_cmd_init_call(void)
{
    VGRCmdProtocolTypedef mVGRCmdProtocol[VGR_STATE_MAX] = {
    ///tag-insert-gender-vp-protocol-pos-21

        // {VGR_ASR_MAN, {10012, 0xAF2B, 0}},      //识别到男生
        // {VGR_ASR_WMAN, {10013, 0xAF2C, 0}},     //识别到女生
    };
    vgr_cmd_param_init(mVGRCmdProtocol);
}
#endif   //USE_WMAN_VPR


#if USE_SED_CRY  
SedCryCmdProtocolTypedef gSedCryCmdProtocol = {0};
void cry_cloud_cmd_param_init(const SedCryCmdProtocolTypedef sedCryCmdProtocol)
{
    memcpy((void *)&gSedCryCmdProtocol, (void *)&sedCryCmdProtocol, sizeof(SedCryCmdProtocolTypedef));
}
void cry_cmd_init_call(void)
{
    SedCryCmdProtocolTypedef mSedCryCmdProtocol = {
    ///tag-insert-cry-detect-protocol-pos-22
        // CRY_CHECKED_SUCCESS, {10010, 0xAF2C, 0}     //监测到哭声
    };
    cry_cloud_cmd_param_init(mSedCryCmdProtocol);
}
#endif   //USE_SED_CRY

#if USE_SED_SNORE  
SedSnoreCmdProtocolTypedef gSedSnoreCmdProtocol = {0};
void snore_cmd_param_init(const SedSnoreCmdProtocolTypedef sedSnoreCloudCmdProtocol)
{
    memcpy((void *)&gSedSnoreCmdProtocol, (void *)&sedSnoreCloudCmdProtocol, sizeof(SedSnoreCmdProtocolTypedef));
}
void snore_cmd_init_call(void)
{
    SedSnoreCmdProtocolTypedef mSedSnoreCmdProtocol = {
    ///tag-insert-snore-detect-protocol-pos-23
    
        // {SNORE_CHECKED_SUCCESS, {10011, 0xAF2C, 0}},     //监测到鼾声
    };
    snore_cmd_param_init(mSedSnoreCmdProtocol);
}
#endif   //USE_SED_SNORE

#if USE_GCC_DOA  
DOACmdProtocolTypedef gDOACmdProtocol[DOA_STATE_MAX] = {0};
void doa_cmd_param_init(const DOACmdProtocolTypedef *doaCloudCmdProtocol)
{
    memcpy((void *)gDOACmdProtocol, (void *)doaCloudCmdProtocol, sizeof(DOACmdProtocolTypedef)*DOA_STATE_MAX);
}
void doa_cmd_init_call(void)
{
    DOACmdProtocolTypedef mDOACmdProtocol[DOA_STATE_MAX] = {
    ///tag-insert-doa-angle-protocol-pos-24

        // {DOA_CHECKED_ANGLE_0,  {10003, 0xAF2B, 1}},     //识别到0度
        // {DOA_CHECKED_ANGLE_10, {10003, 0xAF2C, 1}},    //识别到10度
    };
    doa_cmd_param_init(mDOACmdProtocol);
}
#endif   //USE_AI_DOA
#endif //(UART_PROTOCOL_VER == 3)
