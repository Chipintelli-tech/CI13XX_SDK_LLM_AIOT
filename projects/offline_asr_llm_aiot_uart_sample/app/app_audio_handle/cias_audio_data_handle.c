#include "cias_audio_data_handle.h"
#include "ci_log.h"
#include "FreeRTOS.h"
#include "queue.h"
#include <stdint.h>
#include <string.h>
#include "cias_network_msg_send_task.h"
#include "semphr.h"
#include "cias_network_msg_protocol.h"
#include "codec_manager.h"
#include "ci_assert.h"
#include "cias_common.h"
#include "cias_voice_upload.h"
#include "status_share.h"
#include "cias_audio_data_handle.h"
#include "timers.h"
#include "cias_aiot_protocol.h"
#include "ci_agc.h"
#include "user_config.h"
#include "system_msg_deal.h"
#include "cwsl_app_handle.h"
#include "cwsl_manage.h"
#include "ci_flash_data_info.h"
#include "flash_manage_outside_port.h"

#if SIMPLE_AUDIO_PLAYER_ENABLE
#include "simple_audio_player.h"
#include "player_data_fetcher.h"
#else
#include "audio_play_api.h"
#endif
#if NET_AUDIO_PLAY_BY_OPUS && !SIMPLE_AUDIO_PLAYER_ENABLE
#include "opus.h"
#include "debug.h"
#include "opus_types.h"
#include "opus_private.h"
#include "opus_defines.h"
#endif
#if USE_NN_VAD
#include "temporal_vad_api.h"
extern nn_vad_config_t nn_vad_config;
#endif
#if USE_AEC_MODULE
#include "ci_adapt_aec.h"
extern aec_config_t aec_config;
#endif
static void play_done_callback(cmd_handle_t cmd_handle)
{
}
extern CiasAiotRunParamTypedef gCiasAiotRunParam;
extern CiasAiotFuncParamTypedef gCiasAiotFuncParam;
#if USE_NN_VAD
/**
 * @brief 根据灵敏度设置nn vad 最小人声DB和长时能量基础
 * 
 * @param sen 灵敏度;取值在0~6
 * @param aec_inc_db aec期间base增加值;取值在0~2
 * @return 0:失败 1：成功
 */
uint8_t nn_vad_set_sen(uint8_t sen,uint8_t aec_inc_db)
{
    if(sen<0 || sen>6 || aec_inc_db<0 || aec_inc_db>2)
    {
        mprintf("invalid param nn_vad_set_sen set err, sen = %d,aec_inc_db = %d\r\n",sen,aec_inc_db);
        return 0;
    }
    mprintf("nn_vad_set_sen set sen = %d,aec_inc_db = %d\r\n",sen,aec_inc_db);
    float tvad_long_base_table[7]= {5300000.0f,4050000.0f,1750000.0f,720000.0f,160000.0f,17000.0f,5000.0f};
    float tvad_min_energy_table[7] = {1750000.0f,1300000.0f,1140000.0f,800000.0f,520000.0f,160000.0f,70000.0f};
    float tvad_aec_inc_base_table[2][7] = 
    {1700000.0f,550000.0f,450000.0f,280000.0f,140000.0f,33000.0f,2000.0f,
     2600000.0f,1250000.0f,1050000.0f,580000.0f,340000.0f,73000.0f,6100.0f};
    nn_vad_config.tvad_long_base_en = tvad_long_base_table[sen];
    nn_vad_config.tvad_min_speech_en = tvad_min_energy_table[sen];
    if(aec_inc_db == 0)
    nn_vad_config.tvad_aec_long_base_offset = 0.0f;
    else
    nn_vad_config.tvad_aec_long_base_offset = tvad_aec_inc_base_table[aec_inc_db-1][sen];
    return 1;
}

#endif
static void play_end_callback() 
{ 
#if (PLAYER_CONTROL_PA)
    audio_play_hw_pa_da_ctl(DISABLE,true);
    gCiasAiotRunParam.pa_start_flag =false;
    mprintf("pa_off\r\n");
#else
    audio_play_hw_pa_da_ctl(DISABLE,false);
#endif
    if (!gCiasAiotFuncParam.upload_play_full_duplex)
    {
        gCiasAiotRunParam.half_duplex_cloud_starting = false;
        gCiasAiotRunParam.stop_collect_pcm_flag = false;
    }

}

#if SIMPLE_AUDIO_PLAYER_ENABLE
static void data_request_callback(int32_t data_size) 
{
    uint32_t request_len = data_size;
    mprintf("===PLAY_DATA_GET\r\n");
    cias_send_cmd_and_data(PLAY_DATA_GET, &request_len, 4, DEF_FILL);
    update_awake_time();
}
#else
void pcm_data_play_task(void *parameter)
{
#if NET_AUDIO_PLAY_BY_PCM
    uint8_t pcm_play_buffer[512] = {0};
    uint32_t write_pcm_addr_cpy = 0;
    while (1)
    {
        if (xStreamBufferBytesAvailable(gCiasAiotRunParam.pcm_play_data_stream_buffer) >= 512) // 固定512字节，否则会出现播放卡顿
        {
            xSemaphoreTake(gCiasAiotRunParam.pcm_play_data_stream_semaphore, pdMS_TO_TICKS(300));
            memset(pcm_play_buffer, 0, sizeof(pcm_play_buffer));
            int rx_pcm_play_size = xStreamBufferReceive(gCiasAiotRunParam.pcm_play_data_stream_buffer, pcm_play_buffer, 512, pdMS_TO_TICKS(500));
            if (rx_pcm_play_size > 0)
            {
                //mprintf("rx_pcm_play_size = %d\r\n", rx_pcm_play_size);
                cm_get_pcm_buffer(PLAY_CODEC_ID, &write_pcm_addr_cpy, 100); // TODO HSL
                int8_t *pData = (int8_t *)write_pcm_addr_cpy;
                // for (int i = 0; i < rx_pcm_play_size; i++)    // 数据复制一分进行播放，不复制会出现音频播放加快
                // {
                //     pData[2 * i] = pcm_play_buffer[i];
                //     pData[2 * i + 1] = pcm_play_buffer[i];
                // }
                memcpy(pData,pcm_play_buffer,rx_pcm_play_size);
                if (0 == write_pcm_addr_cpy)
                {
                    mprintf("write_pcm_addr_cpy error...\r\n");
                    continue;
                }
                else
                {
                    //mprintf("send pcm data to play...\r\n");
                    ciss_set(CI_SS_PLAY_STATE, CI_SS_PLAY_STATE_PLAYING);  //更新播放中状态
                    cm_write_codec(PLAY_CODEC_ID, (void *)write_pcm_addr_cpy, pdMS_TO_TICKS(100));
                }
            }
            xSemaphoreGive(gCiasAiotRunParam.pcm_play_data_stream_semaphore);
        }
        else
        {
            if(ciss_get(CI_SS_PLAY_STATE) == CI_SS_PLAY_STATE_PLAYING)
            {
                //mprintf("pcm_play_data_stream_buffer = %d\r\n", xStreamBufferBytesAvailable(gCiasAiotRunParam.pcm_play_data_stream_buffer));
                if(xStreamBufferBytesAvailable(gCiasAiotRunParam.pcm_play_data_stream_buffer) < 512)
                {
                    set_audio_play_state(AUDIO_PLAY_STATE_STOP);
                    ciss_set(CI_SS_PLAY_STATE, CI_SS_PLAY_STATE_IDLE);  //更新播放中状态
                }
           }
           else
           {
                vTaskDelay(5);
           }
            
        }
    }
#endif 
   
}
#endif
int32_t aiot_wifi_msg_callback(const uint8_t *msg_buf)
{
    int32_t ret = RETURN_OK;
    static uint8_t ans_cmd_buf[6] = {0};
    /*这里将数据发送到需要的BUF中,例如下面*/
    cias_standard_head_t *pheader = (cias_standard_head_t *)(msg_buf);
    wifi_communicate_cmd_t wifi_cmd = (wifi_communicate_cmd_t)pheader->type;
    uint16_t msg_offset = sizeof(cias_standard_head_t);
    if (wifi_cmd != PLAY_DATA_GET)
        ci_logdebug(LOG_MEDIA, "[wifi msg:]recv type: %04x\n", wifi_cmd);
    ans_cmd_buf[0] = wifi_cmd & 0xff;
    ans_cmd_buf[1] = (wifi_cmd >> 8) & 0xff;
    switch (wifi_cmd)
    {
    case SET_AUDIO_EXIT_WAKE_UP:
        if (pheader->len == 1)
        {
            uint8_t param = msg_buf[msg_offset];
            gCiasAiotFuncParam.is_play_exit_wakeup_voice = param;
            mprintf("SET_AUDIO_EXIT_WAKE_UP = %d\r\n", param);
            exit_wakeup_deal(1);
            mprintf("gCiasAiotRunParam.is_vad_force_on_flag = %d\r\n", gCiasAiotRunParam.is_vad_force_on_flag);
            if(!gCiasAiotRunParam.is_vad_force_on_flag)
            {
                gCiasAiotRunParam.wake_up_pcm_frame_count = 0;
                gCiasAiotRunParam.upload_pcm_frame_count = 0;
                gCiasAiotRunParam.speex_compress_frame_count = 0;
                gCiasAiotRunParam.vad_start_pcm_frame_count = 0;

                if(gCiasAiotRunParam.is_vad_on_flag)
                {
                    gCiasAiotRunParam.is_vad_on_flag = false;
                    mprintf("\r\n---vad end---\r\n");
                    cias_aiot_vad_end_handle(0x0);
                }
                gCiasAiotRunParam.speex_compress_is_busy = false;
                gCiasAiotRunParam.pcm_upload_is_busy = false;
                gCiasAiotRunParam.compress_pcm_to_wifi_flag = false;
                gCiasAiotRunParam.upload_pcm_to_wifi_flag = false;
                gCiasAiotRunParam.wait_play_end_flag = false;
                gCiasAiotRunParam.cloud_play_state = CLOUD_PLAY_END;
                // gCiasAiotRunParam.need_send_vad_start_flag = false;
                // 播放参数初始化

                gCiasAiotRunParam.play_cloud_data_flag = false;
                gCiasAiotRunParam.request_play_data_flag = false;
                gCiasAiotRunParam.rcv_cloud_play_data_flag = false;
                gCiasAiotRunParam.cloud_play_data_total_len = 0;
                if (!gCiasAiotFuncParam.upload_play_full_duplex && !gCiasAiotRunParam.is_vad_ending_flag)
                {
                    gCiasAiotRunParam.stop_collect_pcm_flag = false;
                }
                gCiasAiotRunParam.play_cloud_end_flag = true;
            }
            
        }
        else
        {
            goto PARSE_WIFI_MSG_ERR;
        }
        break;
    case PCM_DENOISE_ENABLE:
        if (pheader->len == 1)
        {
            uint8_t param = msg_buf[msg_offset];
            if (param == 1)
            {
                mprintf("set upload pcm by denoise\r\n");
            }
            else
            {
                mprintf("sset upload pcm no denoise\r\n");
            }
            gCiasAiotFuncParam.upload_audio_by_denoise = param;
        }
        else
        {
            goto PARSE_WIFI_MSG_ERR;
        }
        break;
    #if USE_NN_VAD
    case SET_VAD_SENSITIVITY: // 设置vad灵敏度(0/1/2/3/4/5/6,等级越高越灵敏),AEC期间灵敏度偏移增加DB值（0/1/2）
        if (pheader->len == 2)
        {
            uint8_t sensitivity_val = msg_buf[msg_offset];
            uint8_t aec_inc_db = msg_buf[msg_offset+1];
            if(!nn_vad_set_sen(sensitivity_val,aec_inc_db))
            {
                goto PARSE_WIFI_MSG_ERR;
            }
        }
        else
        {
           goto PARSE_WIFI_MSG_ERR;
        }
        break;
    case SET_VAD_FILTER_FRAME:
        if (pheader->len == 1)
        {
            uint8_t param = msg_buf[msg_offset];
            if (param < 13)
            {
                mprintf("SET_VAD_FILTER_FRAME set = %d, error(13-25),force set 13\r\n", param);
                param = 13;
            }
            else if(param > 25)
            {
                mprintf("SET_VAD_FILTER_FRAME set = %d, error(13-25),force set 25\r\n", param);
                param = 25;
            }
            else
            {
                mprintf("SET_VAD_FILTER_FRAME set = %d\r\n", param);
            }
            nn_vad_config.tvad_valid_num = param;
        }
        else
        {
            goto PARSE_WIFI_MSG_ERR;
        }
        break;
    case SET_VAD_SENSITIVITY_ACTIVATE_LENTH:
        if (pheader->len == 1)
        {
            uint8_t param = msg_buf[msg_offset];
            if (param < 10)
            {
                mprintf("SET_VAD_SENSITIVITY_ACTIVATE_LENTH set = %d, error(10-40),force set 10\r\n", param);
                param = 10;
            }
            else if(param > 40)
            {
                mprintf("SET_VAD_SENSITIVITY_ACTIVATE_LENTH set = %d, error(10-40),force set 40\r\n", param);
                param = 40;
            }
            else
            {
                mprintf("SET_VAD_SENSITIVITY_ACTIVATE_LENTH set = %d\r\n", param);
            }
            nn_vad_config.tvad_end_delay = param;
        }
        else
        {
            goto PARSE_WIFI_MSG_ERR;
        }
        break;
    case SET_VAD_START_MAX_TIMEOUT:
        if (pheader->len == 2)
        {
            uint16_t param = msg_buf[msg_offset];
            param |= (msg_buf[msg_offset + 1] << 8);
            if (param < 1)
            {
                mprintf("SET_VAD_START_MAX_TIMEOUT set = %d, error(1-15),force set 1\r\n", param);
                gCiasAiotFuncParam.vad_start_max_timeout = 1;
                param = 1;
            }
            else if(param > 15)
            {
                mprintf("SET_VAD_START_MAX_TIMEOUT set = %d, error(1-15),force set 15\r\n", param);
                gCiasAiotFuncParam.vad_start_max_timeout = 15;
                param = 15;
            }
            else
            {
                mprintf("SET_VAD_START_MAX_TIMEOUT set = %d\r\n", param);
                gCiasAiotFuncParam.vad_start_max_timeout = param;
            }
            nn_vad_config.tvad_on_timeout = param*62;
        }
        else
        {
            goto PARSE_WIFI_MSG_ERR;
        }
        break;
    case SET_VAD_MAX_TIMEOUT_ENABLE:
        if (pheader->len == 1)
        {
            uint8_t param = msg_buf[msg_offset];
            if (param != 1 && param != 0)
            {
                mprintf("SET_VAD_MAX_TIMEOUT_ENABLE set = %d, error(1 or 0)\r\n", param);
                goto PARSE_WIFI_MSG_ERR;
            }
            else
            {
                mprintf("SET_VAD_START_MAX_TIMEOUT set = %d\r\n", param);
                nn_vad_config.tvad_timeout_enable = (bool)param;
            }
        }
        else
        {
            goto PARSE_WIFI_MSG_ERR;
        }
        break;
    case SET_VAD_VAILD_CHECK_MODE:
        if (pheader->len == 1)
        {
            uint8_t param = msg_buf[msg_offset];
            if (param != 1 && param != 2)
            {
                mprintf("SET_VAD_VAILD_CHECK_MODE set = %d, error(1 or 2)\r\n", param);
                goto PARSE_WIFI_MSG_ERR;
            }
            else
            {
                mprintf("SET_VAD_VAILD_CHECK_MODE set = %d\r\n", param);
                nn_vad_config.vad_upload_mode = param;
            }
        }
        else
        {
            goto PARSE_WIFI_MSG_ERR;
        }
        break;
    #endif
        case SET_PLAY_VOICE_ID:
        if (pheader->len == 3)
        {
            uint16_t param = msg_buf[msg_offset];
            param |= (msg_buf[msg_offset + 1] << 8);
            bool m_flag = msg_buf[msg_offset + 2];
            mprintf("SET_PLAY_VOICE_ID set  voice id = %d\r\n", param);
            prompt_play_by_voice_id(param, default_play_done_callback, m_flag);
        }
        else
        {
            goto PARSE_WIFI_MSG_ERR;
        }
        break;
    case SET_WAKE_UP_CONTINUE_TIME:
        if (pheader->len == 2)
        {
            uint16_t param = msg_buf[msg_offset];
            param |= (msg_buf[msg_offset + 1] << 8);
            mprintf("SET_WAKE_UP_CONTINUE_TIME set %d S\r\n", param);
            gCiasAiotFuncParam.wake_up_continue_timeout = param;
            update_awake_time();
        }
        else
        {
            goto PARSE_WIFI_MSG_ERR;
        }
        break;
    case SET_ENTER_WAKE_UP:
        if (pheader->len == 1)
        {
            uint8_t param = msg_buf[msg_offset];
            asr_wakeup_on_handle();
            gCiasAiotFuncParam.is_play_enter_wakeup_voice = param;
            ciss_set(CI_SS_CMD_STATE, CI_SS_CMD_IS_WAKEUP);
            ciss_set(CI_SS_CMD_STATE_FOR_SSP, CI_SS_CMD_IS_WAKEUP);
            enter_wakeup_deal_v1(gCiasAiotFuncParam.wake_up_continue_timeout * 1000, NULL);
            if (param == 1)
            {
                mprintf("SET_ENTER_WAKE_UP 1\r\n");
                prompt_play_by_voice_id(1, default_play_done_callback, 1);
            }
            else
            {
                mprintf("SET_ENTER_WAKE_UP 0\r\n");
            }
        }
        else
        {
            goto PARSE_WIFI_MSG_ERR;
        }
        break;
    case SET_INTERACTION_NULTI_ROUND_ENABLE:
        if (pheader->len == 1)
        {
            uint8_t param = msg_buf[msg_offset];
            mprintf("SET_INTERACTION_NULTI_ROUND_ENABLE value  = %d\r\n", param);
            gCiasAiotFuncParam.interaction_multi_round = param;
            if(get_wakeup_state() == SYS_STATE_WAKEUP)
            {
                mprintf("gCiasAiotRunParam.is_wake_up_flag set true\r\n");
                gCiasAiotRunParam.is_wake_up_flag = true;
            }
        }
        else
        {
            goto PARSE_WIFI_MSG_ERR;
        }
        break;
    case UPLOAD_PLAY_FULL_DUPLEX_EANBLE:
        if (pheader->len == 1)
        {
            uint8_t param = msg_buf[msg_offset];
            mprintf("UPLOAD_PLAY_FULL_DUPLEX_EANBLE value = %d\r\n", param);
            gCiasAiotFuncParam.upload_play_full_duplex = param;
        }
        else
        {
            goto PARSE_WIFI_MSG_ERR;
        }
        break;
    case SET_AUDIO_VOLUME:
        if (pheader->len == 1)
        {
            uint8_t param = msg_buf[msg_offset];
            if (param < VOLUME_MIN || param > VOLUME_MAX)
            {
                goto PARSE_WIFI_MSG_ERR;
            }
            else
            {
                vol_set(param);
                mprintf("set SET_AUDIO_VOLUME\r\n");
            }
        }
        else
        {
            goto PARSE_WIFI_MSG_ERR;
        }
        break;
    case SET_AUDIO_COMPRESS_TYPE:
        mprintf("set SET_AUDIO_COMPRESS_TYPE\r\n");
        break;
    case SET_VOLUME_MUTE_STATE:
        mprintf("set SET_AUDIO_COMPRESS_TYPE\r\n");
        if (pheader->len == 1)
        {
            uint8_t param = msg_buf[msg_offset];
            if (param == 1)
            {
                power_amplifier_off();   //关闭功放使能-静音模式
            }
            else if (param == 0)
            {
                power_amplifier_on();    // 开启功放使能-关闭静音模式
            }
            else
            {
                goto PARSE_WIFI_MSG_ERR;
            }
        }
        else
        {
            goto PARSE_WIFI_MSG_ERR;
        }
        break;
    case SET_AUDIO_START_RECORD:
        mprintf("set SET_AUDIO_START_RECORD\r\n");
        asr_wakeup_on_handle();
        cias_aiot_vad_start_handle(VAD_START);
        gCiasAiotRunParam.is_vad_on_flag = true;
        gCiasAiotRunParam.is_vad_force_on_flag = true;
        if (!gCiasAiotFuncParam.upload_play_full_duplex || gCiasAiotFuncParam.vad_start_stop_paly)
        {
            gCiasAiotRunParam.cloud_play_state = CLOUD_PLAY_END;
            gCiasAiotRunParam.request_play_data_flag = false;
        }
        break;
    case SET_AUDIO_STOP_RECORD:
        if(gCiasAiotRunParam.is_vad_force_on_flag)
        {
            mprintf("set SET_AUDIO_STOP_RECORD\r\n");
            gCiasAiotRunParam.is_vad_force_on_flag = false;
            cias_aiot_vad_end_handle(0x0);
            gCiasAiotRunParam.is_vad_on_flag = false;
            gCiasAiotRunParam.stop_collect_pcm_flag = true; // 最后执行
        }
        break;
    case VAD_START_STOP_PLAY:
        mprintf("set VAD_START_STOP_PLAY\r\n");
        if (pheader->len == 1)
        {
            uint8_t param = msg_buf[msg_offset];
            mprintf("VAD_START_STOP_PLAY value = %d\r\n", param);
            gCiasAiotFuncParam.vad_start_stop_paly = param;
        }
        else
        {
            goto PARSE_WIFI_MSG_ERR;
        }
        break;
#if AUDIO_DATA_PLAY_BY_UART
    case NET_PLAY_START:
        mprintf("NET_PLAY_START.......\r\n");
        if (!gCiasAiotFuncParam.upload_play_full_duplex)
        {
            gCiasAiotRunParam.half_duplex_cloud_starting = true;
            if(gCiasAiotRunParam.is_vad_on_flag)
            {
                gCiasAiotRunParam.is_vad_on_flag =false;
                mprintf("\r\n---vad end---\r\n");
                cias_aiot_vad_end_handle(0x0);
            }
            else
            {
                gCiasAiotRunParam.stop_collect_pcm_flag = true;
                gCiasAiotRunParam.compress_pcm_to_wifi_flag = false;
                gCiasAiotRunParam.upload_pcm_to_wifi_flag = false;
                xStreamBufferReset(gCiasAiotRunParam.pcm_compress_stream_buffer);
                #if !AUDIO_COMPRESS_RECORD_DISABLE
                xQueueReset(gCiasAiotRunParam.pcm_upload_queue);
                #endif
            }
            ciss_set(CI_SS_VOX_VAD_CLEAR, 1);
        }
#if USE_CWSL
        uint16_t timeout_cnt =0;
        extern cwsl_app_t cwsl_app;
        if (ciss_get(CI_SS_START_SLEEP_PROCESS) == 0 && cwsl_app.app_mode != CWSL_APP_REC)
        {
            #if USE_AEC_MODULE
            ciss_set(CI_SS_CWSL_AEC_MUTE_STATE,CI_SS_CWSL_AEC_MUTE_OFF);
            #endif
            set_state_enter_wakeup(EXIT_WAKEUP_TIME); // 更新退出唤醒时间
            sys_ignore_exit_msg_in_queue();        
            // cwsl_reg_record_stop();
            cwsl_exit_reg_word();
            cwsl_app.app_mode = CWSL_APP_REC;
            prompt_play_by_cmd_id(CWSL_EXIT_REGISTRATION, -1, NULL, true);
            #if	SIMPLE_AUDIO_PLAYER_ENABLE
            while(sap_get_state() != SAP_STATE_IDLE && timeout_cnt<1000)
            #else
            vTaskDelay(pdMS_TO_TICKS(2));            //老播放器播放任务收到并处理停止事件需要时间
            while(AUDIO_PLAY_STATE_IDLE != get_audio_play_state() && timeout_cnt<1000)
            #endif
            {
                timeout_cnt++;
                vTaskDelay(pdMS_TO_TICKS(2));
            }
        }
#endif
#if	SIMPLE_AUDIO_PLAYER_ENABLE
        if (prompt_is_playing())
        {
            prompt_stop_play();
        }
        {
            gCiasAiotRunParam.cloud_play_state = CLOUD_PLAY_START;
            gCiasAiotRunParam.request_play_data_flag = false;
            #if NET_AUDIO_PLAY_BY_G722
            pdf_cloud_pre_init(NET_AUDIO_PLAY_STREAM_SIZE);
            sap_play_stream("g722", NET_AUDIO_PLAY_STREAM_SIZE, REQUEST_ONE_FRAME_SEZIE, play_end_callback, data_request_callback);
            #elif NET_AUDIO_PLAY_BY_PCM
            pdf_cloud_pre_init(NET_AUDIO_PLAY_STREAM_SIZE);
            sap_play_stream("pcm", NET_AUDIO_PLAY_STREAM_SIZE, REQUEST_ONE_FRAME_SEZIE, play_end_callback, data_request_callback);
            #elif NET_AUDIO_PLAY_BY_MP3
            pdf_cloud_pre_init(NET_AUDIO_PLAY_STREAM_SIZE);
            sap_play_stream("MP3", NET_AUDIO_PLAY_STREAM_SIZE, REQUEST_ONE_FRAME_SEZIE, play_end_callback, data_request_callback);
            #elif NET_AUDIO_PLAY_BY_OPUS
            pdf_cloud_pre_init(NET_AUDIO_PLAY_STREAM_SIZE);
            sap_play_stream("opus", NET_AUDIO_PLAY_STREAM_SIZE, REQUEST_ONE_FRAME_SEZIE, play_end_callback, data_request_callback);
            #endif
            data_request_callback(REQUEST_ONE_FRAME_SEZIE);
            data_request_callback(REQUEST_ONE_FRAME_SEZIE);
        }
#else		
        #if NET_AUDIO_PLAY_BY_MP3	
        gCiasAiotRunParam.request_play_data_flag = false;
        stop_play(NULL, NULL);
        outside_clear_stream(mp3_player, mp3_player_end);
        audio_play_mp3_clear();	
        set_curr_outside_handle(mp3_player, mp3_player_end);
        #endif
		xStreamBufferReset(gCiasAiotRunParam.pcm_play_data_stream_buffer);
		gCiasAiotRunParam.rcv_cloud_play_data_flag = false;
#if NET_AUDIO_PLAY_BY_PCM||NET_AUDIO_PLAY_BY_OPUS
        mprintf("init play card...\r\n");
        cm_stop_codec(PLAY_CODEC_ID, CODEC_OUTPUT);    //清中断
        audio_pre_rslt_out_play_card_init(); // 重新初始化声卡
        cm_start_codec(PLAY_CODEC_ID, CODEC_OUTPUT);
        cm_set_codec_mute(PLAY_CODEC_ID, CODEC_OUTPUT, 3, DISABLE);
#endif
        request_play_data_func();   //预先请求两帧播放数据
        request_play_data_func(); 
        gCiasAiotRunParam.request_play_data_flag = true;
#endif
        #if CLOUD_ANS_TIME_OUT_ENEABLE
        xTimerStop(gCiasAiotRunParam.cloud_ans_count_timer, 0);
        #endif

        if (gCiasAiotRunParam.cloud_ans_time_out_flag)
        {
            gCiasAiotRunParam.cloud_ans_time_out_flag = false;
        }
        gCiasAiotRunParam.play_cloud_data_flag = true;
        gCiasAiotRunParam.cloud_parse_is_busy_flag = false; 
        gCiasAiotRunParam.play_cloud_end_flag = false;
        gCiasAiotRunParam.request_play_count = 0;
		gCiasAiotRunParam.request_play_try_count = 0;
        break;
    case NET_PLAY_END:
        if (!gCiasAiotRunParam.is_vad_on_flag)
        {
            gCiasAiotRunParam.cloud_play_state = CLOUD_PLAY_END;
            gCiasAiotRunParam.request_play_data_flag = false;
#if NET_AUDIO_PLAY_BY_MP3 && !SIMPLE_AUDIO_PLAYER_ENABLE
            stop_play(NULL, NULL);
            outside_clear_stream(mp3_player, mp3_player_end);
            set_curr_outside_handle(mp3_player, mp3_player_end);
#endif
        }
        break;
    case PLAY_DATA_RECV:
        mprintf("pheader->len = %d\r\n", pheader->len);
        gCiasAiotRunParam.request_play_try_count = 0; // 清除超时参数
#if	SIMPLE_AUDIO_PLAYER_ENABLE
        if (!gCiasAiotRunParam.play_cloud_end_flag && (gCiasAiotRunParam.cloud_play_state != CLOUD_PLAYING_DATA_WITING_TIMEOUT 
            && gCiasAiotRunParam.cloud_play_state != CLOUD_PLAY_END))
#else
        if (!gCiasAiotRunParam.play_cloud_end_flag)
#endif
        {
            if (pheader->len > 0)
            {
#if	SIMPLE_AUDIO_PLAYER_ENABLE
		        pdf_push_data((uint8_t*)(msg_buf + msg_offset), pheader->len, pdMS_TO_TICKS(1000));
#else
                gCiasAiotRunParam.request_play_count = 0;
#if NET_AUDIO_PLAY_BY_MP3
                ret = outside_write_stream(mp3_player, (uint32_t)(msg_buf + msg_offset), pheader->len, false);
                if (RETURN_OK != ret)
                {
                    mprintf("outside_write_stream write fail...\r\n");
                }
                play_with_outside(0, "mp3", play_end_callback);
#endif
#if NET_AUDIO_PLAY_BY_PCM
                int rx_pcm_play_size = xStreamBufferSend(gCiasAiotRunParam.pcm_play_data_stream_buffer, (uint32_t)(msg_buf + msg_offset), pheader->len, pdMS_TO_TICKS(1000));
                if (rx_pcm_play_size != pheader->len)
                {
                    mprintf("send pcm_play_data_stream_buffer error\r\n");
                }
#endif
                gCiasAiotRunParam.rcv_cloud_play_data_flag = true;
#endif
            }
            else
            {
                mprintf("rcv play null data...\r\n");
            }
        }
        else
        {
            mprintf("rcv err play data\r\n");
        }
        break;
    case PLAY_DATA_END:
        mprintf("auido paly finish...\r\n");
        mprintf("pheader->len = %d\r\n", pheader->len);
        gCiasAiotRunParam.play_cloud_end_flag = true;  
#if	SIMPLE_AUDIO_PLAYER_ENABLE
        if (pheader->len > 0)
        {
		    pdf_push_data((uint8_t*)(msg_buf + msg_offset), pheader->len, pdMS_TO_TICKS(1000));
        }
#else   //精简播放器数据请求任务在播放结束后不能立刻释放,由play_cloud_end_flag控制
        gCiasAiotRunParam.request_play_data_flag = false;
#if NET_AUDIO_PLAY_BY_MP3
        if (pheader->len > 0)
        {
            ret = outside_write_stream(mp3_player, (uint32_t)(msg_buf + msg_offset), pheader->len, false);
            if (RETURN_OK != ret)
            {
                mprintf("outside_write_stream write fail...\r\n");
            }
           
            //ret = outside_write_stream(mp3_player, (uint32_t)(space), 1024, false); // 解决末尾吞音问题
            //play_with_outside(0, "mp3", NULL);
        }
        else
        {
            //ret = outside_write_stream(mp3_player, (uint32_t)(space), 1024, false); // 解决末尾吞音问题
            //play_with_outside(0, "mp3", NULL);
        }
#endif
#if NET_AUDIO_PLAY_BY_PCM
        if (pheader->len > 0)
        {
            int rx_pcm_play_size = xStreamBufferSend(gCiasAiotRunParam.pcm_play_data_stream_buffer, (uint32_t)(msg_buf + msg_offset), pheader->len, pdMS_TO_TICKS(1000));
            if (rx_pcm_play_size != pheader->len)
            {
                mprintf("send pcm_play_data_stream_buffer error\r\n");
            }
        }
#endif
#endif
        break;
    case NET_PLAY_STOP: // 立即停止播放
        mprintf("===rcv NET_PLAY_STOP\r\n");
#if SIMPLE_AUDIO_PLAYER_ENABLE	
        sap_stop();
#else
#if NET_AUDIO_PLAY_BY_MP3
        stop_play(NULL, NULL);
        outside_clear_stream(mp3_player, mp3_player_end);
        set_curr_outside_handle(mp3_player, mp3_player_end);
#endif
#if NET_AUDIO_PLAY_BY_PCM
        xStreamBufferReset(gCiasAiotRunParam.pcm_play_data_stream_buffer);
#endif
#endif
#if USE_AEC_MODULE
        ciss_set(CI_SS_PLAY_STATE, CI_SS_PLAY_STATE_PLAYING_TO_IDLE); // 设置播放结束
#else
        ciss_set(CI_SS_PLAY_STATE, CI_SS_PLAY_STATE_IDLE); // 设置播放结束
#endif
        gCiasAiotRunParam.request_play_try_count = 0;
        gCiasAiotRunParam.play_cloud_data_flag = false;
        gCiasAiotRunParam.request_play_data_flag = false;
        gCiasAiotRunParam.wait_play_end_flag = false;
        gCiasAiotRunParam.rcv_cloud_play_data_flag = false;
        if(!gCiasAiotRunParam.is_vad_ending_flag)
        gCiasAiotRunParam.stop_collect_pcm_flag = false;
        cias_send_cmd(PLAY_TTS_END, DEF_FILL);
        break;
#endif
    case SET_NET_PLAY_STATE:
        if (pheader->len == 1)
        {
            uint8_t param = msg_buf[msg_offset];
            mprintf("SET_NET_PLAY_STATE set = %d\r\n", param);
            if (param == 1)
            {
                ciss_set(CI_SS_PLAY_STATE, CI_SS_PLAY_STATE_PLAYING);  //更新播放中状态
            }
            else if (param == 0)
            {
                #if USE_AEC_MODULE
                ciss_set(CI_SS_PLAY_STATE, CI_SS_PLAY_STATE_PLAYING_TO_IDLE); // 设置播放结束
                #else
                ciss_set(CI_SS_PLAY_STATE, CI_SS_PLAY_STATE_IDLE); // 设置播放结束
                #endif
            }
            else
            {
                goto PARSE_WIFI_MSG_ERR;
            }
        }
        break;
    case WIFI_CONNECTED: // wifi已连接成功
        wifi_current_state_set(WIFI_CONNECTED_STATE);
        mprintf("WIFI_CONNECTED ...\r\n");
        if (pheader->len == 3)
        {
            uint16_t param = msg_buf[msg_offset];
            param |= (msg_buf[msg_offset + 1] << 8);
            bool m_flag = msg_buf[msg_offset + 2];
            mprintf("SET_PLAY_VOICE_ID set = %d\r\n", param);
            prompt_play_by_voice_id(param, default_play_done_callback, m_flag);
        }
        else
        {
            goto PARSE_WIFI_MSG_ERR;
        }
        break;
    case CLOUD_CONNECTED: // 云平台已连接成功
        mprintf("CLOUD_CONNECTED...\r\n");
        wifi_current_state_set(CLOUD_CONNECTED_STATE);
        if (pheader->len == 3)
        {
            uint16_t param = msg_buf[msg_offset];
            param |= (msg_buf[msg_offset + 1] << 8);
            bool m_flag = msg_buf[msg_offset + 2];
            mprintf("SET_PLAY_VOICE_ID set = %d\r\n", param);
            prompt_play_by_voice_id(param, default_play_done_callback, m_flag);
        }
        else
        {
            goto PARSE_WIFI_MSG_ERR;
        }
        break;
    case WIFI_DISCONNECTED: // wifi已断开连接
        mprintf("WIFI_DISCONNECTED !!!\r\n");
        wifi_current_state_set(CLOUD_DISCONNECT_STATE);
        if (pheader->len == 3)
        {
            uint16_t param = msg_buf[msg_offset];
            param |= (msg_buf[msg_offset + 1] << 8);
            bool m_flag = msg_buf[msg_offset + 2];
            mprintf("SET_PLAY_VOICE_ID set = %d\r\n", param);
            prompt_play_by_voice_id(param, default_play_done_callback, m_flag);
        }
        else
        {
            goto PARSE_WIFI_MSG_ERR;
        }
        break;
    case NET_CONFIG_FAIL: // wifi已断开连接
        mprintf("NET_CONFIG_FAIL !!!\r\n");
        if (pheader->len == 3)
        {
            uint16_t param = msg_buf[msg_offset];
            param |= (msg_buf[msg_offset + 1] << 8);
            bool m_flag = msg_buf[msg_offset + 2];
            mprintf("SET_PLAY_VOICE_ID set = %d\r\n", param);
            prompt_play_by_voice_id(param, default_play_done_callback, m_flag);
        }
        else
        {
            goto PARSE_WIFI_MSG_ERR;
        }
        break;
    case NET_CONFIG_SUCCESS:
        mprintf("NET_CONFIG_SUCCESS !!!\r\n");
        if (pheader->len == 3)
        {
            uint16_t param = msg_buf[msg_offset];
            param |= (msg_buf[msg_offset + 1] << 8);
            bool m_flag = msg_buf[msg_offset + 2];
            mprintf("NET_CONFIG_SUCCESS set = %d\r\n", param);
            prompt_play_by_voice_id(param, default_play_done_callback, m_flag);
        }
        else
        {
            goto PARSE_WIFI_MSG_ERR;
        }
        break;
    case IOT_QUITE_WAKE_UP_MODE: // 退出唤醒模式
        // gCiasAiotRunParam.is_wake_up_flag = false;
        // asr_wakeup_exit_handle();   // 退出唤醒
        break;
    case CIAS_AUDIO_RST:
        dpmu_software_reset_system_config();
        break;
#if AUTO_GET_AEC_GAIN
    case CIAS_AEC_GET_MIC_REF_GAIN:
        mprintf("enter CIAS_AEC_GET_MIC_REF_GAIN!!!\r\n");
        if (pheader->len == 1)
        {
            gCiasAiotFuncParam.aec_gain_get_state = GET_AEC_GAIN_MIC;

            if(msg_buf[msg_offset] <= VOLUME_MAX && msg_buf[msg_offset] >= VOLUME_MIN)
            vol_set(msg_buf[msg_offset]);
            else
            vol_set(DEFAULT_EXPECT_VOLUM);

            mprintf("vol set = %d\r\n", msg_buf[msg_offset]);
            xTimerStop(gCiasAiotRunParam.cloud_ans_count_timer, 0);//本地识别到则停止云端超时
            // pause_asr(0, 1);
            prompt_play_by_voice_id(GET_AEC_GAIN_AUDIO_ID, NULL, true);  //播放测试音频
        }
        else
        {
            goto PARSE_WIFI_MSG_ERR;
        }
        break;
#endif
#if USE_AEC_MODULE
    case AEC_SINGLE_SCALE_SET:
    if (pheader->len == 2)
    {
        uint16_t param = msg_buf[msg_offset];
        param |= (msg_buf[msg_offset + 1] << 8);
        aec_config.single_ratio = (float)param/100.0f;
        mprintf("AEC_SINGLE_SCALE_SET = %d\r\n", (int32_t)(aec_config.single_ratio*100.0f));
    }
    else
    {
        goto PARSE_WIFI_MSG_ERR;
    }
    break;
    case AEC_DOUBLE_SCALE_SET:
    if (pheader->len == 2)
    {
        uint16_t param = msg_buf[msg_offset];
        param |= (msg_buf[msg_offset + 1] << 8);
        aec_config.double_ratio = (float)param/100.0f;
        mprintf("AEC_DOUBLE_SCALE_SET = %d\r\n", (int32_t)(aec_config.double_ratio*100.0f));
    }
    else
    {
        goto PARSE_WIFI_MSG_ERR;
    }
    break;
#endif
    case CIAS_GET_SOFT_VER:
    {
        product_version_t fw_version;
        get_fw_version(&fw_version);
        ans_cmd_buf[3] = (fw_version.soft_ware_version >> 16) & 0xff;
        ans_cmd_buf[4] = (fw_version.soft_ware_version >> 8) & 0xff;
        ans_cmd_buf[5] = fw_version.soft_ware_version & 0xff;
        break;
    }
#if CI_OTA_ENABLE 
    case CIAS_OTA_START:
        /*OTA固件只做解保护, 应用侧需在复位进OTA前先解开flash写保护*/
        if(0 == post_flash_protect(DISABLE))
        {
            mprintf("enter OTA MODE !!!\r\n");
            write_ota_mcu_status(0x05);
            vTaskDelay(pdMS_TO_TICKS(20));
            dpmu_software_reset_system_config();
        }
        else
        {
            mprintf("release flash protect timeout,please retry\r\n");
        }
		break;
#endif
#if IIS_CHANNEL_ENG_CALC_EANBLE
    case CIAS_FACTORY_START: // 开始测试
        mprintf("CIAS_FACTORY_START==\r\n");
        if (pheader->len == 5)
        {
            uint8_t micl_enable = msg_buf[msg_offset];
            uint8_t micr_enable = msg_buf[msg_offset + 1];
            uint8_t refl_enable = msg_buf[msg_offset + 2];
            uint8_t refr_enable = msg_buf[msg_offset + 3];
            uint8_t real_upload_flag = msg_buf[msg_offset + 4];
            mprintf("micl_enable = %d\r\n", micl_enable);
            mprintf("micr_enable = %d\r\n", micr_enable);
            mprintf("refl_enable = %d\r\n", refl_enable);
            mprintf("refr_enable = %d\r\n", refr_enable);
            mprintf("real_upload_flag = %d\r\n", real_upload_flag);
            gCiasAiotFuncParam.micl_eng_db_calc_flag = micl_enable;
            gCiasAiotFuncParam.micr_eng_db_calc_flag = micr_enable;
            gCiasAiotFuncParam.refl_eng_db_calc_flag = refl_enable;
            gCiasAiotFuncParam.refr_eng_db_calc_flag = refr_enable;
            gCiasAiotFuncParam.upload_factory_test_real_val_flag = real_upload_flag;
        }
        else
        {
            goto PARSE_WIFI_MSG_ERR;
        }
        if (!cias_factory_test_init())
        {
           goto PARSE_WIFI_MSG_ERR;
        }
        break;
    case CIAS_FACTORY_TEST_ENG_THR_SET:
        if (pheader->len == 4)
        {
            uint8_t micl_thr = msg_buf[msg_offset];
            uint8_t micr_thr = msg_buf[msg_offset + 1];
            uint8_t refl_thr = msg_buf[msg_offset + 2];
            uint8_t refr_thr = msg_buf[msg_offset + 3];
            bool thr_set_flag = true;
            mprintf("CIAS_FACTORY_TEST_ENG_THR_SET MICL THR = %ddb\r\n", micl_thr);
            mprintf("CIAS_FACTORY_TEST_ENG_THR_SET MICR THR= %ddb\r\n", micr_thr);
            mprintf("CIAS_FACTORY_TEST_ENG_THR_SET REFL THR = %ddb\r\n", refl_thr);
            mprintf("CIAS_FACTORY_TEST_ENG_THR_SET REFR THR = %ddb\r\n", refr_thr);
            if (micl_thr > 0 && micl_thr <= 255)
            {
                gCiasAiotFuncParam.micl_db_thr_val = micl_thr;
            }
            else
            {
                thr_set_flag = false;
            }
            if (micr_thr > 0 && micr_thr <= 255)
            {
                gCiasAiotFuncParam.micr_db_thr_val = micr_thr;
            }
            else
            {
                thr_set_flag = false;
            }
            if (refl_thr > 0 && refl_thr <= 255)
            {
                gCiasAiotFuncParam.refl_db_thr_val = refl_thr;
            }
            else
            {
                thr_set_flag = false;
            }
            if (refr_thr > 0 && refr_thr <= 255)
            {
                gCiasAiotFuncParam.refr_db_thr_val = refr_thr;
            }
            else
            {
                thr_set_flag = false;
            }
            if(!thr_set_flag)
            {
                mprintf("[CIAS_FACTORY_TEST_ENG_THR_SET]:thr set err\r\n");
                goto PARSE_WIFI_MSG_ERR;
            }
        }
        else
        {
            goto PARSE_WIFI_MSG_ERR;
        }
        break;
#endif
    case SET_CLOUD_ANS_TIMEOUT_EXIT:
        mprintf("SET_CLOUD_ANS_TIMEOUT_EXIT set\r\n");
        #if CLOUD_ANS_TIME_OUT_ENEABLE
            xTimerStop(gCiasAiotRunParam.cloud_ans_count_timer, 0); 
        #endif
        gCiasAiotRunParam.cloud_parse_is_busy_flag = false;
        break;
    #if USE_CWSL
	case CWSL_UART_REGISTRATION_WAKE: /*学习唤醒词*/
    case CWSL_UART_REGISTRATION_CMD:  /*学习命令词*/
    case CWSL_UART_EXIT_REGISTRATION: /*退出学习*/
    case CWSL_UART_DELETE_WAKE:       /*删除唤醒词*/
    case CWSL_UART_DELETE_WAKE_1:     /*删除唤醒词一*/
    case CWSL_UART_DELETE_WAKE_2:     /*删除唤醒词二*/
    case CWSL_UART_DELETE_CMD:        /*删除命令词*/
        mprintf("CWSL_UART_REGISTRATION %X\r\n", wifi_cmd);
        if(get_wakeup_state() != SYS_STATE_WAKEUP)
        {
            asr_wakeup_on_handle();
            gCiasAiotFuncParam.is_play_enter_wakeup_voice = 0;
            ciss_set(CI_SS_CMD_STATE, CI_SS_CMD_IS_WAKEUP);
            ciss_set(CI_SS_CMD_STATE_FOR_SSP, CI_SS_CMD_IS_WAKEUP);
            enter_wakeup_deal(gCiasAiotFuncParam.wake_up_continue_timeout * 1000, NULL);
        }
        else
        {
            update_awake_time(); // 更新本地唤醒时间
        }
        ciss_set(CI_SS_START_SLEEP_PROCESS, 0);
        cwsl_app_process_asr_msg(NULL, NULL, wifi_cmd);
        if (wifi_cmd == CWSL_UART_REGISTRATION_WAKE || wifi_cmd == CWSL_UART_REGISTRATION_CMD)
            return 0;
        break;
    #endif
    case SET_FORCE_VAD_END:
        mprintf("==SET_FORCE_VAD_END\r\n");
        if(gCiasAiotRunParam.is_vad_on_flag)
        {
            gCiasAiotRunParam.is_vad_on_flag = false;
            cias_aiot_vad_end_handle(0x0);
        }
        break;
    default:
        goto PARSE_WIFI_MSG_ERR;
        break;
    }
    ans_cmd_buf[2] = 0x01;   //执行成功
    if(wifi_cmd == CIAS_GET_SOFT_VER)
    {
        cias_send_cmd_and_data(CIAS_CMD_EXEC_STATE, ans_cmd_buf, 6, DEF_FILL);
    }
    else
    {
        cias_send_cmd_and_data(CIAS_CMD_EXEC_STATE, ans_cmd_buf, 3, DEF_FILL);
    }
    return 0;
PARSE_WIFI_MSG_ERR:
    mprintf("parse wifi msg error:pheader-len = %d\r\n", pheader->len);
    ans_cmd_buf[2] = 0x02;   //执行失败
    cias_send_cmd_and_data(CIAS_CMD_EXEC_STATE, ans_cmd_buf, 3, DEF_FILL);
return -1;
}
#if !SIMPLE_AUDIO_PLAYER_ENABLE && AUDIO_DATA_PLAY_BY_UART
void request_play_data_func(void)   //老播放器使用该函数请求云端数据
{
    uint8_t request_len[4] = {0};
#if NET_AUDIO_PLAY_BY_MP3
    mprintf("request one frame2, play buffer data size =%d\r\n", xStreamBufferBytesAvailable(mp3_player));
#endif
    request_len[0] = (REQUEST_ONE_FRAME_SEZIE & 0xff);
    request_len[1] = ((REQUEST_ONE_FRAME_SEZIE >> 8) & 0xff);
    request_len[2] = ((REQUEST_ONE_FRAME_SEZIE >> 16) & 0xff);
    request_len[3] = ((REQUEST_ONE_FRAME_SEZIE >> 24) & 0xff);
    if (gCiasAiotRunParam.request_play_count++ > 30)
    {
        gCiasAiotRunParam.request_play_data_flag = false;
    }
    cias_send_cmd_and_data(PLAY_DATA_GET, request_len, 4, DEF_FILL);
    update_awake_time(); // 更新本地唤醒时间
}
void request_play_data_task(void *parameter)
{
    static int try_count = 0;
    bool ret = false;
    while (1)
    {
        if (gCiasAiotRunParam.request_play_data_flag)
        {
#if NET_AUDIO_PLAY_BY_MP3
            if (xStreamBufferBytesAvailable(mp3_player) < PLAY_BUF_GET_DATA_MIN_SIZE)
#elif NET_AUDIO_PLAY_BY_PCM || NET_AUDIO_PLAY_BY_OPUS
            if ((xStreamBufferBytesAvailable(gCiasAiotRunParam.pcm_play_data_stream_buffer) < PLAY_BUF_GET_DATA_MIN_SIZE))
#endif
            {
                request_play_data_func();
            }
        }
        if (gCiasAiotRunParam.play_cloud_data_flag) //&& gCiasAiotRunParam.rcv_cloud_play_data_flag
        {
#if NET_AUDIO_PLAY_BY_MP3
            if (xStreamBufferBytesAvailable(mp3_player) == 0) // 播放完成
#elif NET_AUDIO_PLAY_BY_PCM || NET_AUDIO_PLAY_BY_OPUS
            if (xStreamBufferBytesAvailable(gCiasAiotRunParam.pcm_play_data_stream_buffer) < 512)
#endif
            {
                if (gCiasAiotRunParam.play_cloud_end_flag)
                {
                    if (gCiasAiotRunParam.request_play_try_count >= 10)
                    {
                        ret = true;
                    }
                }
                else if (gCiasAiotRunParam.request_play_try_count >= 30)
                {
                    ret = true;
                }
                if (ret)
                {
                    mprintf("play stop sync state to wifi ....\r\n");
                    ret = false;
                    ciss_set(CI_SS_PLAY_STATE, CI_SS_PLAY_STATE_PLAYING_TO_IDLE); // 设置播放结束
                    gCiasAiotRunParam.request_play_try_count = 0;
                    gCiasAiotRunParam.play_cloud_data_flag = false;
                    gCiasAiotRunParam.request_play_data_flag = false;
                    gCiasAiotRunParam.wait_play_end_flag = false;
                    gCiasAiotRunParam.rcv_cloud_play_data_flag = false;
                    if(!gCiasAiotRunParam.is_vad_ending_flag)
                    gCiasAiotRunParam.stop_collect_pcm_flag = false;
#if NET_AUDIO_PLAY_BY_MP3
                    stop_play(NULL, NULL); // 必须保留，不然下一段播放音频会保留上一段音频数据
#elif NET_AUDIO_PLAY_BY_PCM || NET_AUDIO_PLAY_BY_OPUS
            cm_stop_codec(PLAY_CODEC_ID, CODEC_OUTPUT);
            cm_set_codec_mute(PLAY_CODEC_ID, CODEC_OUTPUT, 3, DISABLE);
#endif
                    int try_count = 30;
                    while(try_count--)   //等待播放状态同步完成
                    {
                        if(gCiasAiotRunParam.mp3_play_finish_flag)
                        {
                            break;
                        }
                        else
                        {
                            mprintf("===wait audio play over\r\n");
                            vTaskDelay(pdMS_TO_TICKS(10));
                        }
                    }
                    cias_send_cmd(PLAY_TTS_END, DEF_FILL);
                }
                gCiasAiotRunParam.request_play_try_count++;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}
#endif

bool cias_online_func_init(void)
{
    // get_vad_end_mute_frame(gCiasAiotFuncParam.vad_end_mute_param_index); // 获取vad静音产生的帧数
#if AUDIO_DATA_PLAY_BY_UART
#if !SIMPLE_AUDIO_PLAYER_ENABLE
    #if NET_AUDIO_PLAY_BY_MP3
    if(!audio_player_param_init())
    {
        mprintf("error %s  %d\n", __func__, __LINE__);
        return false;
    }
    #endif
    if (!xTaskCreate(request_play_data_task, "request_play_data_task", 512, NULL, 4, NULL)) // 请求播放数据任务
    {
        mprintf("error %s  %d\n", __func__, __LINE__);
        return false;
    }
    #if (NET_AUDIO_PLAY_BY_PCM || NET_AUDIO_PLAY_BY_OPUS)
    if (!xTaskCreate(pcm_data_play_task, "pcm_data_play_task", 512, NULL, 4, NULL)) // pcm播放任务
    {
        mprintf("error %s  %d\n", __func__, __LINE__);
        return false;
    }
    #endif
#endif
#endif
#if WIFI_CMD_BY_UART || AUDIO_DATA_PLAY_BY_UART || AUDIO_DATA_UPLOAD_BY_UART
    if (!network_port_recv_queue_init())
    {
        mprintf("error %s  %d\n", __func__, __LINE__);
        return false;
    }
    if (!xTaskCreate(network_recv_data_task, "network_recv_data_task", 512, NULL, 4, NULL)) // 接收WiFi数据任务
    {
        mprintf("error %s  %d\n", __func__, __LINE__);
        return false;
    }
    network_uart_port_init();   //配置交互串口参数
    if (!voice_upload_task_init())
    {
        mprintf("error %s  %d\n", __func__, __LINE__);
        return false;
    }
    if(!network_send_task_init())
    {
        mprintf("error network_send_task_init error\r\n");
        return false;
    }
    if (!xTaskCreate(network_send_data_task, "network_send_data_task", 512, NULL, 4, NULL)) // 通过串口上传语音任务
    {
        mprintf("error %s  %d\n", __func__, __LINE__);
        return false;
    }
#endif
    return true;
}
cinv_item_ret_t write_ota_mcu_status(uint8_t status)
{
    uint8_t flag = status;
	return cinv_item_write(NVDATA_ID_OTA_MCU_STATUS, sizeof(uint8_t), &flag);
}