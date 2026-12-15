/***********************************************************************
Copyright (c) 2011, Skype Limited. All rights reserved.
Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions
are met:
- Redistributions of source code must retain the above copyright notice,
this list of conditions and the following disclaimer.
- Redistributions in binary form must reproduce the above copyright
notice, this list of conditions and the following disclaimer in the
documentation and/or other materials provided with the distribution.
- Neither the name of Internet Society, IETF or IETF Trust, nor the
names of specific contributors, may be used to endorse or promote
products derived from this software without specific prior written
permission.
THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE
LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
POSSIBILITY OF SUCH DAMAGE.
***********************************************************************/


/* Comment out the next line for floating-point code */

#ifndef OPUS_CONFIG_H
#define OPUS_CONFIG_H 

#include "user_config.h"
#include "ci_log.h"

#include "FreeRTOS.h"
#include "task.h"

/** 
 * @brief OPUS SILK引擎使能
 * @note  默认关闭，1为开启，0为关闭
 * @note 资源紧张时，建议关闭
*/
#ifndef OPUS_SILK_ENABLE
#define OPUS_SILK_ENABLE    0
#endif
/**
 * @brief OPUS 双声道支持
 * @note  默认关闭，1为开启，0为关闭
 * @note  资源紧张时，建议关闭
 */
#ifndef OPUS_STEREO_ENABLE
#define OPUS_STEREO_ENABLE  0
#endif
/**
 * @brief OPUS 可变比特率支持
 * @note  默认关闭，1为开启，0为关闭
 * @note  资源紧张时，建议关闭
 */
#ifndef OPUS_VBR_ENABLE
#define OPUS_VBR_ENABLE     0
#endif
/** 
 * @brief OPUS 计算复杂度等级
 * @note  默认4，范围0-10
 * @note 取值大于等于5时会开启高通滤波器
*/
#ifndef OPUS_COMPLEXITY_LEVEL
#define OPUS_COMPLEXITY_LEVEL 4
#endif


#ifdef OPUS_DEBUG
#define opus_debug(fmt, ...)    mprintf(fmt, ##__VA_ARGS__)
#else
#define opus_debug(fmt, ...)
#endif

#endif /* CONFIG_H */
