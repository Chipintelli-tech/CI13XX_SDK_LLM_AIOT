#ifndef __USER_MSG_DEAL_H__
#define __USER_MSG_DEAL_H__

#ifdef __cplusplus
extern "C"
{
#endif

/**
 * @brief 按命令词ID响应asr消息处理
 * 
 * @param asr_msg 
 * @param cmd_handle 
 * @param cmd_id 
 * @return uint32_t 
 */
uint32_t deal_asr_msg_by_cmd_id(sys_msg_asr_data_t *asr_msg, cmd_handle_t cmd_handle, uint16_t cmd_id);

/**
 * @brief 按语义ID响应asr消息处理
 * 
 * @param asr_msg 
 * @param cmd_handle 
 * @param semantic_id 
 * @return uint32_t 
 */
uint32_t deal_asr_msg_by_semantic_id(sys_msg_asr_data_t *asr_msg, cmd_handle_t cmd_handle, uint32_t semantic_id);

/**
 * @brief 用户自定义消息处理
 * 
 * @param msg 
 * @return uint32_t 
 */
uint32_t deal_userdef_msg(sys_msg_t *msg);

/**
 * @brief 按键消息处理
 * 
 * @param msg 
 * @return uint32_t 
 */
void userapp_deal_key_msg(sys_msg_key_data_t  *key_msg);


// 如下宏仅在UART_PROTOCOL_VER==3时使用
#define PLAY_MAXIMUM_VOLUME   (-1)
#define PLAY_MINIMUM_VOLUME   (-1)
#define PLAY_TURN_UP_VOLUME   (-1)
#define PLAY_TURN_DOWN_VOLUME (-1)
#define PLAY_ENABLE           (-1)
#define PLAY_DISABLE          (-1)


#define MULTI_WAKE_UP_NET_SWITCH 0
#define SWITCH_WAKEWORD_ID  0


typedef struct
{
    uint16_t cmd_id;             /* 唤醒词的命令词id或切换命令id  */
    uint8_t  net_id;             /* 唤醒网络id       */
    uint16_t play_id;            /* 切换后的播报id   */
}wakeup_data;


int volume_control_by_cmdid(uint16_t funID);
int change_wakeup_net_by_cmdid(uint16_t funID);
int change_wakeup_net_by_asr(void);
uint8_t get_wakeup_net_by_cmd_id(uint16_t cmd_id);
extern uint8_t get_wakeup_net(void);
extern void set_wakeup_net(uint8_t wakeup_net);
uint16_t get_wakeword_play_id_by_net_id(uint8_t net_id);
int change_wakeup_net_by_assign_cmd_id(uint16_t funID);
bool check_current_play_is_passive(uint16_t cmd_id);
#ifdef __cplusplus
}
#endif

#endif
