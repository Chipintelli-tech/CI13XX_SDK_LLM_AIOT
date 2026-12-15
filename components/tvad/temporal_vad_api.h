/**
  ******************************************************************************
  * @文件    temporal_vad_api.h
  * @版本    V1.0.0
  * @日期    2026-04-29
  * @概要    vad
  ******************************************************************************
  * @注意
  *
  * 版权归chipintelli公司所有，未经允许不得使用或修改
  *
  ******************************************************************************
  */ 

#ifndef  __TEMPORAL_VAD_API_H__
#define  __TEMPORAL_VAD_API_H__

#include <stdint.h>

#ifdef __cplusplus
extern "C"{
#endif

//TVAD 参数
typedef struct 
{
    uint8_t tvad_end_delay;
    uint8_t vad_upload_mode;
    uint8_t tvad_valid_num;
    uint32_t tvad_on_timeout;
    bool tvad_timeout_enable;
    float tvad_min_speech_en;
    float tvad_long_base_en;
    float tvad_aec_long_base_offset;
    uint8_t tvad_mark_enable;
}nn_vad_config_t;

typedef enum      
{
    TD_VAD_OUT_OTHER   = 0,  // 外部获取的静音状态和其他的状态
    TD_VAD_OUT_START   = 1,  // 外部获取的 TVAD_START 标识
    TD_VAD_OUT_END     = 2,  // 外部获取的 TVAD_END 标识
}tvad_transition_t;  

struct vad_context ;
typedef struct vad_context *tvad_handle;

//获取句柄
tvad_handle get_tvad_handle(void);

void tvad_init(tvad_handle tvad);

void tvad_destory(tvad_handle tvad);

/**
 * @brief  外界强制内部tvad为end状态
 * 
 * @return int 
 */
uint8_t frcoe_temporal_vad_toidle(void);

/**
 * @brief 获取触发的vad_start是否为正常
 * @note 检测当vad_start是否为真实活跃语音（可能是误触，阈值设为VAD_VALID_FRAMES帧）
 *  每一帧的vad是否有效必须先调用，vad_process_frame，进行计算
 * @param tvad 
 * @return uint8_t 0:处于无效状态；1：处于有效状态
 */

uint8_t get_voice_is_valid(tvad_handle tvad);
/**
 * @brief Get the tvad state object
 * 
 * @param tvad tvad状态
 * @param pcm pcm数据
 * @param len pcm长度
 * @return tvad_transition_t 
 */
tvad_transition_t get_tvad_state(tvad_handle tvad, const short * pcm, uint16_t len);

int set_nn_vad_mark_flag(short *pcm_data,int frame_len,int vadResult,uint8_t tvad_mark_enable);
#if !DEBUG_ZDT
bool calc_update_tvad_state(short *pcm_data, int pcm_data_size);
#endif
int ci_tvad_version(void);

#ifdef __cplusplus
}
#endif
#endif  /* __TEMPORAL_VAD_API_H__ */
