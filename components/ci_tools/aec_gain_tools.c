#include "codec_manager.h"
#include <string.h>
#include <stdbool.h>
#include "FreeRTOS.h"
#include "task.h"
#include "sdk_default_config.h"
#include "cias_aiot_protocol.h"
#include "status_share.h"
#include "user_config.h"
#include "aec_gain_tools.h"
#if AUTO_GET_AEC_GAIN
#include "alg_preprocess.h"
#include "cias_network_msg_protocol.h"
#include "es7243e.h"
#include "ci_adapt_aec.h"
extern aec_config_t aec_config;
extern float es7243e_init_gain;
#endif

extern CiasAiotRunParamTypedef gCiasAiotRunParam;
extern CiasAiotFuncParamTypedef gCiasAiotFuncParam;
/*****************************************AEC自动获取增益工具*******************************************/
#if AUTO_GET_AEC_GAIN
extern cm_codec_hw_info_t host_mic_hw_info;
extern audio_capture_t audio_capture;
extern void es7243e_alc_maxgain_set(float gain);
extern int8_t es7243e_alc_gate_en(es7243e_alc_gate_t ALC_gate);
/* 自动增益测试上下文，跨帧/跨状态保持 */
typedef struct
{
    uint8_t volume;               /* 测试用播报音量档位 */
    int32_t sum_mic_eng;          /* 采集窗口内 mic 能量累加 */
    int32_t sum_ref_eng;          /* 采集窗口内 ref 能量累加 */
    uint8_t cnt;                  /* 启动阶段丢弃帧计数 */
    uint8_t err_cnt;              /* 连续异常计数 */
    uint8_t frame_cnt;            /* 有效采集帧数 */
    float   aec_enable_thr;       /* ref 最小门限 */
    bool    calc_flag;
    bool    ref_lower_bound_set;  /* 下限是否已记录 */
} aec_gain_test_ctx_t;

static aec_gain_test_ctx_t g_aec_test = {0};

/* 按档位设置播报音量，内部完成与硬件音量范围的映射 */
static void aec_gain_play_volume(uint8_t level)
{
    audio_play_set_vol_gain((SET_MAX_VOLUME - SET_MIN_VOLUME) * level / VOLUME_MAX + SET_MIN_VOLUME);
}

/* 读取当前 ref 增益（外部codec双通道取es7243e，否则取内部codec右声道） */
static int32_t aec_gain_ref_get(void)
{
#if !REF_IN_FROM_INNER_CODEC
    if(audio_capture.mic_channel_num == 2)
        return (int32_t)es7243e_init_gain;
#endif
    return aec_config.alc_off_codec_adc_gain_r;
}

/* 调整 ref 增益并下发硬件（越界返回 false） */
static bool aec_gain_ref_adjust(int32_t delta)
{
#if !REF_IN_FROM_INNER_CODEC
    if(audio_capture.mic_channel_num == 2)
    {
        float next_gain = es7243e_init_gain + (float)delta;
        if(next_gain < -95.5f || next_gain > 32.0f)
            return false;
        es7243e_init_gain = next_gain;
        es7243e_alc_gate_en(ES7243E_ALC_ON);
        es7243e_alc_maxgain_set(es7243e_init_gain);
        es7243e_alc_gate_en(ES7243E_ALC_OFF);
        return true;
    }
#endif
    int32_t next_gain = aec_config.alc_off_codec_adc_gain_r + delta;
    if(next_gain < -18 || next_gain > 28)
        return false;
    aec_config.alc_off_codec_adc_gain_r = next_gain;
    cm_set_codec_adc_gain(HOST_MIC_RECORD_CODEC_ID, CM_CHA_RIGHT, aec_config.alc_off_codec_adc_gain_r);
    return true;
}

/* 调整 mic 增益（越界返回 false） */
static bool aec_gain_mic_adjust(int32_t delta)
{
    int32_t next_l = aec_config.alc_off_codec_adc_gain_l + delta;
    if(next_l < -18 || next_l > 28)
        return false;
#if !REF_IN_FROM_INNER_CODEC
    if(audio_capture.mic_channel_num == 2)
    {
        int32_t next_r = aec_config.alc_off_codec_adc_gain_r + delta;
        if(next_r < -18 || next_r > 28)
            return false;
        aec_config.alc_off_codec_adc_gain_r = next_r;
    }
#endif
    aec_config.alc_off_codec_adc_gain_l = next_l;
    return true;
}

/* 统计窗口判定：丢弃前60帧，最多采集150帧 */
static bool aec_gain_stat_window(void)
{
    return (g_aec_test.cnt >= 60 && g_aec_test.frame_cnt < 150);
}

/* 累加当前帧 mic/ref 能量 */
static void aec_gain_accum_energy(ci_wrapfft_audio *p_audio, bool with_ref)
{
    int64_t mic_sq = 0;
    int64_t ref_sq = 0;

    for(int i = 0; i < AUDIO_CAP_POINT_NUM_PER_FRM; i++)
    {
        mic_sq += p_audio->mic[0][i] * p_audio->mic[0][i];
        if(with_ref)
            ref_sq += p_audio->ref[0][i] * p_audio->ref[0][i];
    }
    g_aec_test.sum_mic_eng += (int32_t)sqrt(mic_sq / AUDIO_CAP_POINT_NUM_PER_FRM);
    if(with_ref)
        g_aec_test.sum_ref_eng += (int32_t)sqrt(ref_sq / AUDIO_CAP_POINT_NUM_PER_FRM);
    g_aec_test.frame_cnt++;
}

/* 进入下一测试阶段并复位统计量 */
static void aec_gain_enter_state(aec_gain_state state)
{
    gCiasAiotFuncParam.aec_gain_get_state = state;
    g_aec_test.err_cnt = 0;
    g_aec_test.sum_mic_eng = 0;
    g_aec_test.sum_ref_eng = 0;
    g_aec_test.frame_cnt = 0;
    g_aec_test.cnt = 0;
}

/* 结束测试，清理全部状态（保留 volume） */
static void aec_gain_reset(void)
{
    gCiasAiotFuncParam.aec_gain_get_state = GET_AEC_GAIN_IDLE;
    g_aec_test.sum_mic_eng = 0;
    g_aec_test.sum_ref_eng = 0;
    g_aec_test.cnt = 0;
    g_aec_test.err_cnt = 0;
    g_aec_test.frame_cnt = 0;
    g_aec_test.aec_enable_thr = 0.0f;
    g_aec_test.calc_flag = false;
    g_aec_test.ref_lower_bound_set = false;
}

/* 上报测试结果 */
static void aec_gain_report_result(uint8_t result)
{
    if(result)
    {
        /* 测试失败，发送失败标志 */
        uint8_t fail_rslt = 1;
        cias_send_cmd_and_data(CIAS_AEC_GAIN_RESULT, &fail_rslt, 1, DEF_FILL);
        return;
    }

    /* 测试成功，打印并上报参数 */
    int32_t ref_gain = aec_gain_ref_get();

    mprintf("\r\n-----------------GET_AEC_PARAM_RESULT-----------------\r\n");
    #if !REF_IN_FROM_INNER_CODEC
    if(audio_capture.mic_channel_num == 2)
    {
        mprintf("SET AEC_PGA_GAIN_L、AEC_PGA_GAIN_R = %d \r\n", aec_config.alc_off_codec_adc_gain_l);
        mprintf("SET OUTSIDE_CODEC_GAIN = %d\r\n", ref_gain);
    }
    else
    #endif
    {
        mprintf("SET AEC_PGA_GAIN_L = %d \r\n", aec_config.alc_off_codec_adc_gain_l);
        mprintf("SET AEC_PGA_GAIN_R = %d\r\n", aec_config.alc_off_codec_adc_gain_r);
    }
    mprintf("SET VOLUME_DEFAULT = %d\r\n", g_aec_test.volume);
    mprintf("SET AEC_REF_ENG_MIN_THR =%d\r\n", (int32_t)g_aec_test.aec_enable_thr);

    uint8_t gain_rslt[6];
    gain_rslt[0] = aec_config.alc_off_codec_adc_gain_l;
    gain_rslt[1] = (uint8_t)ref_gain;
    gain_rslt[2] = ((int32_t)g_aec_test.aec_enable_thr & 0xff);
    gain_rslt[3] = (((int32_t)g_aec_test.aec_enable_thr >> 8) & 0xff);
    gain_rslt[4] = (((int32_t)g_aec_test.aec_enable_thr >> 16) & 0xff);
    gain_rslt[5] = (((int32_t)g_aec_test.aec_enable_thr >> 24) & 0xff);
    cias_send_cmd_and_data(CIAS_AEC_GAIN_RESULT, &gain_rslt, 6, DEF_FILL);
}

void auto_get_aec_gain(ci_wrapfft_audio * p_wrapfft_audio)
{
    do
    {
        /* 阶段1：固定播报音量，减小mic增益直到能量小于阈值 */
        if(gCiasAiotFuncParam.aec_gain_get_state == GET_AEC_GAIN_MIC)
        {
            if(g_aec_test.volume == 0)
                g_aec_test.volume = vol_get();

            if(CI_SS_PLAY_STATE_PLAYING == ciss_get(CI_SS_PLAY_STATE))
            {
                g_aec_test.calc_flag = true;
                if(aec_gain_stat_window())
                    aec_gain_accum_energy(p_wrapfft_audio, false);
                else
                    g_aec_test.cnt++;
            }
            else if(CI_SS_PLAY_STATE_IDLE == ciss_get(CI_SS_PLAY_STATE) && g_aec_test.calc_flag)
            {
                if(g_aec_test.sum_mic_eng != 0)
                {
                    int32_t avg_mic = g_aec_test.sum_mic_eng / g_aec_test.frame_cnt;
                    if(avg_mic > ENERGE_UP_THR)
                    {
                        mprintf("cur mic eng = %d, reduce mic gain\r\n", avg_mic);
                        if(!aec_gain_mic_adjust(-2))
                        {
                            mprintf("mic gain out of range, test fail\r\n");
                            aec_gain_report_result(1);
                            aec_gain_reset();
                            break;
                        }
                        mprintf("now_pga_gain_mic =%d\r\n", aec_config.alc_off_codec_adc_gain_l);
                        prompt_play_by_voice_id(GET_AEC_GAIN_AUDIO_ID, NULL, true);
                    }
                    else
                    {
                        mprintf("dst mic eng = %d, ENERGE_UP_THR = %d, mic gain = %d\r\n", avg_mic,ENERGE_UP_THR,aec_config.alc_off_codec_adc_gain_l);
                        mprintf("\r\n-----------------GET_AEC_GAIN_REF START-----------------\r\n");
                        aec_gain_enter_state(GET_AEC_GAIN_REF);
                        prompt_play_by_voice_id(GET_AEC_GAIN_AUDIO_ID, NULL, true);

                    }
                    g_aec_test.sum_mic_eng = 0;
                    g_aec_test.frame_cnt = 0;
                    g_aec_test.cnt = 0;
                }
                else
                {
                    g_aec_test.err_cnt++;
                    break;
                }
                g_aec_test.calc_flag = false;
            }
        }

        /* 阶段2：调整ref增益，使 mic/2 < ref ≤ mic */
        if(gCiasAiotFuncParam.aec_gain_get_state == GET_AEC_GAIN_REF)
        {
            if(CI_SS_PLAY_STATE_PLAYING == ciss_get(CI_SS_PLAY_STATE))
            {
                g_aec_test.calc_flag = true;
                if(aec_gain_stat_window())
                    aec_gain_accum_energy(p_wrapfft_audio, true);
                else
                    g_aec_test.cnt++;
            }
            else if(CI_SS_PLAY_STATE_IDLE == ciss_get(CI_SS_PLAY_STATE) && g_aec_test.calc_flag)
            {
                if(g_aec_test.sum_mic_eng != 0 && g_aec_test.sum_ref_eng != 0)
                {
                    int32_t avg_mic = g_aec_test.sum_mic_eng / g_aec_test.frame_cnt;
                    int32_t avg_ref = g_aec_test.sum_ref_eng / g_aec_test.frame_cnt;
                    mprintf("mic=%d, ref=%d, ref/mic=%d\r\n", avg_mic, avg_ref, avg_ref / avg_mic);

                    if(avg_ref > avg_mic)
                    {
                        /* ref超过mic → 减小ref增益 */
                        if(!aec_gain_ref_adjust(-2))
                        {
                            mprintf("ref gain out of range, test fail\r\n");
                            aec_gain_report_result(1);
                            aec_gain_reset();
                            break;
                        }
                        mprintf("ref>mic, decrease ref gain=%d\r\n", aec_gain_ref_get());
                        prompt_play_by_voice_id(GET_AEC_GAIN_AUDIO_ID, NULL, true);
                    }
                    else if(avg_ref <= avg_mic / 2)
                    {
                        mprintf("ref<=mic/2, increase ref gain\r\n");
                        if(!aec_gain_ref_adjust(2))
                        {
                            mprintf("ref gain out of range, test fail\r\n");
                            aec_gain_report_result(1);
                            aec_gain_reset();
                            break;
                        }
                        mprintf("now_pga_gain_ref =%d\r\n", aec_gain_ref_get());
                        prompt_play_by_voice_id(GET_AEC_GAIN_AUDIO_ID, NULL, true);
                    }
                    else
                    {
                        mprintf("mic/2 < ref <= mic, done\r\n");
                        mprintf("\r\n-----------------GET_AEC_REF_THR START-----------------\r\n");
                        aec_gain_enter_state(GET_AEC_REF_THR);
                        aec_gain_play_volume(3);
                        prompt_play_by_voice_id(GET_AEC_REF_THR_AUDIO_ID, NULL, true);
                    }
                    g_aec_test.sum_mic_eng = 0;
                    g_aec_test.sum_ref_eng = 0;
                    g_aec_test.frame_cnt = 0;
                    g_aec_test.cnt = 0;
                }
                else
                {
                    g_aec_test.err_cnt++;
                    break;
                }
                g_aec_test.calc_flag = false;
            }
        }

        /* 阶段2：小音量播放另一测试音，取ref最小门限 */
        if(gCiasAiotFuncParam.aec_gain_get_state == GET_AEC_REF_THR)
        {
            if(CI_SS_PLAY_STATE_PLAYING == ciss_get(CI_SS_PLAY_STATE))
            {
                g_aec_test.calc_flag = true;
                if(aec_gain_stat_window())
                {
                    float ref_eng = p_wrapfft_audio->cur_aec_ref_eng;
                    if(g_aec_test.aec_enable_thr < 0.001f || ref_eng < g_aec_test.aec_enable_thr)
                        g_aec_test.aec_enable_thr = ref_eng;
                }
                g_aec_test.cnt++;
            }
            else if(CI_SS_PLAY_STATE_IDLE == ciss_get(CI_SS_PLAY_STATE) && g_aec_test.calc_flag)
            {
                if(g_aec_test.aec_enable_thr > 0.001f)
                {
                    mprintf("GET_AEC_REF_THR done, min_ref_thr = %d\r\n", (int32_t)g_aec_test.aec_enable_thr);
                    gCiasAiotFuncParam.aec_gain_get_state = GET_AEC_GAIN_DONE;
                }
                else
                {
                    g_aec_test.err_cnt++;
                    break;
                }
                g_aec_test.calc_flag = false;
            }
        }

    }while (0);

    if(gCiasAiotFuncParam.aec_gain_get_state == GET_AEC_GAIN_DONE)
    {
        aec_gain_report_result(0);
        aec_gain_play_volume(g_aec_test.volume);
        aec_gain_reset();
    }

    if(gCiasAiotFuncParam.aec_gain_get_state != GET_AEC_GAIN_IDLE)
    {
        if(g_aec_test.err_cnt >= 3)
        {
            mprintf("aec test err\r\n");
            aec_gain_report_result(1);
            aec_gain_reset();
        }
        else if(g_aec_test.err_cnt != 0 && g_aec_test.calc_flag &&
                (CI_SS_PLAY_STATE_IDLE == ciss_get(CI_SS_PLAY_STATE)))
        {
            if(gCiasAiotFuncParam.aec_gain_get_state == GET_AEC_REF_THR)
                prompt_play_by_voice_id(GET_AEC_REF_THR_AUDIO_ID, NULL, true);
            else
                prompt_play_by_voice_id(GET_AEC_GAIN_AUDIO_ID, NULL, true);
            g_aec_test.calc_flag = false;
        }
        update_awake_time(); // 更新本地唤醒时间
    }
}
#endif

/********** (C) COPYRIGHT Chipintelli Technology Co., Ltd. *****END OF FILE****/
