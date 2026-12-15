#ifndef __USER_CONFIG_H__
#define __USER_CONFIG_H__

/* ---------------- 芯片与板级 ----------------
 * 芯片型号由应用工程 user_config.h 的 CI_CHIP_TYPE 提供, 构建时以 -D 传入(与串口参数同一机制),
 * 不跟随应用工程的 USE_BOARD(OTA 固件被多个应用工程共用, 属一对多)。
 * OTA 板级按串口引脚分三族，共用板级文件 CI_OTA_DEMO_BOARD.c:
 *   1302 族(1301/1302/1303/1312) : UART1_TX = PA2, UART1_RX = PA3
 *   1330                          : UART1_TX = PA7, UART1_RX = PB0
 *   其他型号(含 1306)             : UART1_TX = PB7, UART1_RX = PC0
 * UART2 仅分两族: 1302 族 PA5/PA6, 其他型号(含 1306/1330) PB1/PB2。
 * 运行期以协议头中的 chip_name 为准, 无法解析时回退到编译期的 CI_CHIP_TYPE。
 */
#ifndef CI_CHIP_TYPE
#define CI_CHIP_TYPE                1306    /* 单独编译组件时的兜底; 工程构建由应用配置 -D 传入 */
#endif

#define BOARD_PORT_FILE             "CI_OTA_DEMO_BOARD.c"

/* ---------------- 串口通信参数 ----------------
 * 以应用工程 user_config.h 为准，由工程 makefile 提取后以 -D 传入；
 * 未传入时（单独编译本组件）使用下列默认值。
 */
#ifndef CONFIG_CI_LOG_UART
#define CONFIG_CI_LOG_UART          HAL_UART0_BASE
#endif
#ifndef UART_PROTOCOL_NUMBER
#define UART_PROTOCOL_NUMBER        (HAL_UART1_BASE)    /* 默认与网络端(WiFi)通信串口一致 */
#endif
#ifndef UART_PROTOCOL_BAUDRATE
#define UART_PROTOCOL_BAUDRATE      (UART_BaudRate921600)
#endif

/* ---------------- OTA 私有参数 ----------------
 * 可由应用工程 user_config.h 提供, 构建时经 -D 传入(机制同串口参数与 CI_CHIP_TYPE);
 * 应用配置未定义时使用下列默认值。
 */
#ifndef OTA_TIMOUT
#define OTA_TIMOUT                  3               //数据超时时间，单位秒
#endif
#ifndef OTA_RETRY_TIME
#define OTA_RETRY_TIME              3               //数据重复发送次数
#endif

// OTA升级前备份分区配置，1=备份该分区，0=不备份（code1不支持OTA升级，无需备份）
// 升级前备份指定分区，升级失败可回滚恢复
#ifndef OTA_BACKUP_CODE2
#define OTA_BACKUP_CODE2            0
#endif
#ifndef OTA_BACKUP_ASR
#define OTA_BACKUP_ASR              0
#endif
#ifndef OTA_BACKUP_DNN
#define OTA_BACKUP_DNN              0
#endif
#ifndef OTA_BACKUP_VOICE
#define OTA_BACKUP_VOICE            0
#endif
#ifndef OTA_BACKUP_USERFILE
#define OTA_BACKUP_USERFILE         0
#endif
// 是否启用备份流程, 由上面各分区开关推导, 决定升级失败能否回滚
#ifndef OTA_BACKUP_EN
#define OTA_BACKUP_EN               (OTA_BACKUP_CODE2 || OTA_BACKUP_ASR || OTA_BACKUP_DNN || OTA_BACKUP_VOICE || OTA_BACKUP_USERFILE)
#endif

#ifndef OTA_SKIP_UNNEED_PACK
#define OTA_SKIP_UNNEED_PACK        1               //升级模式，0=顺序下发，1=跳包模式
#endif

#endif /* __USER_CONFIG_H__ */
