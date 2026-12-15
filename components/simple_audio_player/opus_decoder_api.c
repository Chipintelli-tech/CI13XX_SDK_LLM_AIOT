#include "user_config.h"
#if	SIMPLE_AUDIO_PLAYER_ENABLE
#include "ci_log.h"
#include "simple_audio_player.h"
#include "romlib_runtime.h"
#include "opus.h"


static void *decoder_init(void)
{
    OpusDecoder *decoder = NULL;
    int size = opus_decoder_get_size(1);

    decoder = (OpusDecoder *)pvPortMalloc(size);
    if(!decoder)
    {
        ci_logerr(CI_LOG_ERROR, "opus decoder malloc failed!\r\n");
        return NULL;
    }

    if (OPUS_OK != opus_decoder_init(decoder, 16000, 1))
    {
        ci_logerr(CI_LOG_ERROR, "opus decoder init failed!\r\n");
        return NULL;
    }

    opus_decoder_ctl(decoder, OPUS_SET_BITRATE(16000));
    opus_decoder_ctl(decoder, OPUS_SET_LSB_DEPTH(16));

    return decoder;
}

static void docoder_deinit(void* decoder_haldle)
{
    OpusDecoder *decoder = (OpusDecoder *)decoder_haldle;
    CI_ASSERT(decoder, "decoder is null");

    if (decoder)
    {
        opus_decoder_destroy(decoder);
        decoder = NULL;
    }
}

static int get_info(void* decoder_handle, uint8_t *data, int *bytes_left, uint8_t *pcm_buf, audio_format_info_t *format_info)
{
    OpusDecoder *decoder = (OpusDecoder *)decoder_handle;
    CI_ASSERT(decoder, "decoder is null");

    if (MASK_ROM_LIB_FUNC->newlibcfunc.strncmp_p(data, "OPUS", 4) == 0)
    {
        format_info->samprate = 16000;
        format_info->bits_per_sample = 16;
        format_info->channels = 1;
        format_info->samples_per_frame = 640;
        format_info->src_data_size = ((uint32_t)data[7] << 24) | \
                                    ((uint32_t)data[6] << 16) | \
                                    ((uint32_t)data[5] << 8) | \
                                    ((uint32_t)data[4]);
        /* .opus包的数据头固定12字节，前4字节为"OPUS",中间4字节为数据长度，后4字节为预留字段 */
        format_info->src_data_size += 12;

        *bytes_left -= 12;

        return 0;
    }
    
    return -1;
}

static int decode_one_frame(void* decoder_handle, uint8_t *data, int *bytes_left, uint8_t *pcm_buf, uint32_t *pcm_data_size)
{
    int decode_point = 0;
    OpusDecoder *decoder = (OpusDecoder *)decoder_handle;

    CI_ASSERT(decoder, "decoder is null");

    if (*bytes_left >= 80)
    {
        decode_point = opus_decode((OpusDecoder *)decoder_handle, data, 80, pcm_buf, 640, 0);
        if (decode_point < 0)
        {
            ci_logerr(CI_LOG_ERROR, "opus decode failed! errcode: %d.\r\n", decode_point);
            return -1;
        }

        *pcm_data_size = decode_point * sizeof(short);
        *bytes_left -= 80;

        return 0;
    }       

    return -1;
}


#if (USE_AUDIO_PLAYER_FMT == 2) || NET_AUDIO_PLAY_BY_OPUS
register_audio_decoder(opus, decoder_init, docoder_deinit, get_info, decode_one_frame); 
#endif
#endif