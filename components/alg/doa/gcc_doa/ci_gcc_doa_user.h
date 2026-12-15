
#ifndef __CI_GCC_DOA_USER_H__
#define __CI_GCC_DOA_USER_H__

#define DISTANCE_30            30
#define DISTANCE_40            40
#define DISTANCE_50            50
#define DISTANCE_60            60
#define DISTANCE_70            70
#define DISTANCE_80            80


#define MIN_FREQ_30            120
#define MIN_FREQ_40            87
#define MIN_FREQ_50            65
#define MIN_FREQ_60            35
#define MIN_FREQ_70            30
#define MIN_FREQ_80            20


#define DISTANCE_30_BASE_SCALE 1.75f
#define DISTANCE_40_BASE_SCALE 1.65f
#define DISTANCE_50_BASE_SCALE 1.75f
#define DISTANCE_60_BASE_SCALE 1.6f
#define DISTANCE_70_BASE_SCALE 1.72f
#define DISTANCE_80_BASE_SCALE 1.72f

typedef struct
{
    bool alg_enable;
    //初始化参数
    int distance;
    int min_freq;
    int max_freq;
    int samplerate;
    float corr_alpha;
    int num_frebin;
    bool denoise_en;
    float energy_thr;
    float reverb_miu;
    int doa_resolut;
    float distance_scale;
} gcc_doa_config_t;

extern int ci_gcc_doa_deal(void *handle, float **fft_in);
#endif