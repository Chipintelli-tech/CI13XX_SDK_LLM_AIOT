/**
 * @file ota_app_config_probe.c
 * @brief OTA 应用配置求值探针(仅构建期使用, 不参与编译)
 *
 * utils/ota_component.mk 用预处理器 -E -P 展开本文件, 输出中的 OTA_MARK_* 行
 * 被转换成 ota_app_config.h 里的 #define, 再以 -include 方式注入 OTA 子工程。
 * 应用工程 user_config.h 通过 -DCI_CONFIG_FILE 交给 sdk_default_config.h 引入,
 * 与真实应用编译的包含顺序一致(用户配置先于 SDK 默认值展开, 不会产生重定义警告)。
 * 条件分支(WIFI_CMD_BY_UART / USE_1302_UART0_MODE / USE_BOARD / MSG_COM_USE_UART_EN)
 * 全部交给预处理器判断, makefile 不再做「第几处出现」之类的文本解析。
 *
 * 必需项缺失时用 #error 直接中断构建, 不静默回落到组件默认值。
 */

/* 文件头注释经 OTA_COMMENT 标记转义输出, 避免在 make/awk 命令行里搬运中文 */
OTA_COMMENT 由 utils/ota_component.mk 构建时生成, 请勿手工修改

/* sdk_default_config.h 会先用 CI_CONFIG_FILE 展开应用 user_config.h, 再补默认值 */
#include "sdk_default_config.h"

#ifndef CI_CHIP_TYPE
#error "OTA配置缺失: CI_CHIP_TYPE(检查 user_config.h 的 USE_BOARD 板级选择)"
#endif
#ifndef CONFIG_CI_LOG_UART
#error "OTA配置缺失: CONFIG_CI_LOG_UART"
#endif
#ifndef OTA_TIMOUT
#error "OTA配置缺失: OTA_TIMOUT"
#endif
#ifndef OTA_RETRY_TIME
#error "OTA配置缺失: OTA_RETRY_TIME"
#endif
#ifndef OTA_BACKUP_CODE2
#error "OTA配置缺失: OTA_BACKUP_CODE2"
#endif
#ifndef OTA_BACKUP_ASR
#error "OTA配置缺失: OTA_BACKUP_ASR"
#endif
#ifndef OTA_BACKUP_DNN
#error "OTA配置缺失: OTA_BACKUP_DNN"
#endif
#ifndef OTA_BACKUP_VOICE
#error "OTA配置缺失: OTA_BACKUP_VOICE"
#endif
#ifndef OTA_BACKUP_USERFILE
#error "OTA配置缺失: OTA_BACKUP_USERFILE"
#endif
#ifndef OTA_SKIP_UNNEED_PACK
#error "OTA配置缺失: OTA_SKIP_UNNEED_PACK"
#endif

OTA_MARK_CI_CHIP_TYPE CI_CHIP_TYPE
OTA_MARK_CONFIG_CI_LOG_UART CONFIG_CI_LOG_UART
OTA_MARK_OTA_TIMOUT OTA_TIMOUT
OTA_MARK_OTA_RETRY_TIME OTA_RETRY_TIME
OTA_MARK_OTA_BACKUP_CODE2 OTA_BACKUP_CODE2
OTA_MARK_OTA_BACKUP_ASR OTA_BACKUP_ASR
OTA_MARK_OTA_BACKUP_DNN OTA_BACKUP_DNN
OTA_MARK_OTA_BACKUP_VOICE OTA_BACKUP_VOICE
OTA_MARK_OTA_BACKUP_USERFILE OTA_BACKUP_USERFILE
OTA_MARK_OTA_SKIP_UNNEED_PACK OTA_SKIP_UNNEED_PACK

/* 时钟源和 LDO3 必须与整机硬件一致: OTA 固件与主应用运行在同一块板子上,
 * 应用 user_config.h 经 sdk_default_config.h 求值后透传, 避免 OTA 阶段时钟/电源配置不一致 */
OTA_MARK_USE_EXTERNAL_CRYSTAL_OSC USE_EXTERNAL_CRYSTAL_OSC
OTA_MARK_USE_INNER_LDO3 USE_INNER_LDO3

/* USE_VPR 由 SDK 配置提供, 未定义按关闭处理 */
#if defined(USE_VPR) && USE_VPR
OTA_MARK_USE_VPR 1
#else
OTA_MARK_USE_VPR 0
#endif

/*
 * 串口取值优先级: 网络端(WiFi)通信串口 > 语音模块(msg_com)通信串口 > 组件默认值。
 * 网络端串口的启用条件与 user_config.h 保持一致, 即
 * AUDIO_DATA_PLAY_BY_UART / AUDIO_DATA_UPLOAD_BY_UART / WIFI_CMD_BY_UART 任一为 1;
 * 两者都未开启时不输出 OTA_MARK_UART_*, 由组件配置的默认值(UART1/921600)兜底。
 */
#if AUDIO_DATA_PLAY_BY_UART || AUDIO_DATA_UPLOAD_BY_UART || WIFI_CMD_BY_UART
#ifndef UART_NUM_SEND_PLAY_AUDIO_NUMBER
#error "OTA配置缺失: 网络端串口已开启, 但未定义 UART_NUM_SEND_PLAY_AUDIO_NUMBER"
#endif
#ifndef UART_NUM_SEND_PLAY_AUDIO_BAUDRATE
#error "OTA配置缺失: 网络端串口已开启, 但未定义 UART_NUM_SEND_PLAY_AUDIO_BAUDRATE"
#endif
OTA_MARK_UART_PROTOCOL_NUMBER UART_NUM_SEND_PLAY_AUDIO_NUMBER
OTA_MARK_UART_PROTOCOL_BAUDRATE UART_NUM_SEND_PLAY_AUDIO_BAUDRATE
#elif defined(MSG_COM_USE_UART_EN) && (MSG_COM_USE_UART_EN)
#ifndef UART_PROTOCOL_NUMBER
#error "OTA配置缺失: MSG_COM_USE_UART_EN 已开启, 但未定义 UART_PROTOCOL_NUMBER"
#endif
#ifndef UART_PROTOCOL_BAUDRATE
#error "OTA配置缺失: MSG_COM_USE_UART_EN 已开启, 但未定义 UART_PROTOCOL_BAUDRATE"
#endif
OTA_MARK_UART_PROTOCOL_NUMBER UART_PROTOCOL_NUMBER
OTA_MARK_UART_PROTOCOL_BAUDRATE UART_PROTOCOL_BAUDRATE
#endif
