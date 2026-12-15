#include <stdio.h>
#include <string.h>
#include <malloc.h>
#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"
#include "timers.h"
#include "ci_flash_data_info.h"
#include "user_config.h"
#include "ci_log.h"
#include "crc.h"
#include "ci130x_core_misc.h"
#include "ci130x_dpmu.h"
#include "ota_config.h"

/**
 * OTA协议处理模块
 *
 * 协议帧格式: HEAD0(0xA5) + HEAD1(0x0F) + LEN(2B) + MSG_TYPE(1B) + DATA(nB) + CRC(2B) + TAIL(0xFF)
 *
 * 主端→CI 消息类型:
 *   0xA0 MSG_TYPE_OTA_VER_PARM_SET  版本及参数设置
 *   0xA3 MSG_TYPE_OTA_START         OTA开始
 *   0xA1 MSG_TYPE_OTA_FIRMWARE      固件数据下发
 *   0xA2 MSG_TYPE_OTA_END           OTA结束
 *   0xA4 MSG_TYPE_OTA_RELAY_SET     中继参数设置
 *   0xA5 MSG_TYPE_OTA_RELAY_DOWNLINK 中继下发
 *
 * CI→主端 消息类型:
 *   0xA0 MSG_TYPE_OTA_VER_PARM_SET_RSP 版本参数设置响应
 *   0xA1 MSG_TYPE_OTA_FIRMWARE_REQ     固件请求（含当前包序号和下一包序号）
 *   0xA2 MSG_TYPE_OTA_STATUS           OTA状态上报
 *   0xA4 MSG_TYPE_OTA_RELAY_RSP        中继设置响应
 *   0xA6 MSG_TYPE_OTA_RELAY_UPLINK     中继上报
 *
 * 数据流: UART接收 → 空闲buffer池 → 满队列 → ota_main_task处理
 * 流控: 空闲buffer池大小=OTA_BUFFER_COUNT，满时丢弃新数据
 */

static TimerHandle_t g_ota_timer = NULL;        // OTA超时定时器，超时后重发上一条响应
static QueueHandle_t g_freebuffer_queue = NULL; // 空闲buffer队列，接收前获取，处理完回收
static QueueHandle_t g_busybuffer_queue = NULL; // 满buffer队列，ISR提交接收到的完整帧
static cias_ota_pack_t ota_recv_pack = {0}; // 队列接收结构体变量

static uint32_t g_ota_retry_time = 0;
static cias_ota_pack_t g_ota_ack_pack; // ack回复函数使用的结构体
extern ota_status_t g_ota_status;
extern ota_protocol_convert_config_t g_protocol_convert_config;
extern bool g_protocol_cfg_valid;
extern int g_valid_row_count;

/** 获取OTA帧中负载数据长度（去除帧类型+校验+帧尾的开销） */
uint16_t get_ota_pack_payload_len(cias_ota_pack_t *ota_pack)
{
    uint16_t payload_len = (((uint16_t)ota_pack->len0 << 8) | ota_pack->len1) - OTA_PACK_PALOAD_HEAD_LEN;
    return payload_len;
}

/** 计算并发送帧的CRC16-CCITT校验值，覆盖帧头+类型+数据 */
static void get_ota_send_pack_crc(cias_ota_pack_t *ota_pack)
{
    uint16_t crc = crc16_ccitt(0, (uint8_t *)ota_pack, OTA_ACK_PACK_HEAD_LEN);
    crc = crc16_ccitt(crc, ota_pack->data, get_ota_pack_payload_len(ota_pack));
    ota_pack->crc0 = crc >> 8;
    ota_pack->crc1 = crc & 0xff;
}

/**
 * 解析版本参数设置帧并校验
 * 提取6个校验使能标志和OTA波特率，然后校验软件版本号
 * @return OTA_SUCC可升级, OTA_ERR_BAUD波特率异常, OTA_ERR_SOFTVER版本相同
 */
static uint8_t parse_and_check_ota_ver_param(uint8_t *recv_data, uint8_t *ota_version)
{
    // 解析保存设置参数
    g_ota_status.enable_check_soft_ver = recv_data[0];
    g_ota_status.enable_check_hard_ver = recv_data[1];
    g_ota_status.enable_check_pid = recv_data[2];
    g_ota_status.enable_check_chip_type = recv_data[3];
    g_ota_status.enable_check_flash_size = recv_data[4];
    g_ota_status.enable_check_part_ver = recv_data[5];
    g_ota_status.ota_uart_baud = recv_data[9] << 24 | recv_data[10] << 16 | recv_data[11] << 8 | recv_data[12];
    mprintf("[o] check: s=%d h=%d p=%d c=%d f=%d v=%d\r\n",g_ota_status.enable_check_soft_ver,g_ota_status.enable_check_hard_ver,g_ota_status.enable_check_pid,g_ota_status.enable_check_chip_type,g_ota_status.enable_check_flash_size,g_ota_status.enable_check_part_ver);
    // 波特率9600~1M之间
    if (g_ota_status.ota_uart_baud != 0 && (g_ota_status.ota_uart_baud < UART_BaudRate2400 || g_ota_status.ota_uart_baud > UART_BaudRate3M))
    {
        return OTA_ERR_BAUD;
    }
    return check_ota_version(&recv_data[6], ota_version);
}

/** 初始化OTA状态响应帧，上报当前OTA状态和原因 */
static void init_ota_ack_pack(cias_ota_pack_t *ota_pack)
{
    ota_pack->head0 = MSG_OTA_HEAD0;
    ota_pack->head1 = MSG_OTA_HEAD1;
    ota_pack->len0 = 0;
    ota_pack->len1 = OTA_ACK_STATUS_LEN; // 帧类型+校验值+帧尾+数据
    ota_pack->msg_type = MSG_TYPE_OTA_STATUS;
    ota_pack->tail = MSG_OTA_TAIL;
    ota_pack->data = pvPortMalloc(OTA_ACK_PACK_LEN);
    if (ota_pack->data == NULL)
    {
        CI_ASSERT(0, "ota ack buffer malloc erro\n");
    }
    ota_pack->data[0] = g_ota_status.ota_state;
    ota_pack->data[1] = g_ota_status.ota_reason;
    get_ota_soft_version(&ota_pack->data[2]);
    get_ota_send_pack_crc(ota_pack);
}

/** 构建版本参数设置响应帧，返回校验结果和本地版本号 */
static void get_ota_ver_param_ack_pack(cias_ota_pack_t *ota_pack, uint8_t result, uint8_t *ota_version_ack)
{
    mprintf("[o] ver ack: %d.%d.%d.%d r=%d\r\n", ota_version_ack[0], ota_version_ack[1], ota_version_ack[2], ota_version_ack[3], result);
    ota_pack->len1 = OTA_ACK_PACK_VER_PARAM_LEN;
    ota_pack->msg_type = MSG_TYPE_OTA_VER_PARM_SET_RSP;
    ota_version_ack[0] = result == 0 ? 0x01 : 0x00;
    memset(ota_pack->data, 0, OTA_ACK_PACK_LEN);
    memcpy(ota_pack->data, ota_version_ack, 4);
    ota_pack->data[4] = result;
    get_ota_send_pack_crc(ota_pack);
}

/**
 * 构建固件请求帧
 * @param ret 写入结果，OTA_SUCC时携带当前包序号，失败时携带错误码
 * @param pkg_current 当前已处理的包序号
 * @param pkg_next 请求主端发送的下一包序号
 */
static void get_ota_req_firmware_pack(cias_ota_pack_t *ota_pack, uint8_t ret, uint16_t pkg_current, uint16_t pkg_next)
{
    ota_pack->len1 = OTA_ACK_PACK_FIRMWAER_REQ_LEN;
    ota_pack->msg_type = MSG_TYPE_OTA_FIRMWARE_REQ;
    memset(ota_pack->data, 0, OTA_ACK_PACK_LEN);
    ota_pack->data[0] = ret == OTA_SUCC ? OTA_STA_SUC : OTA_STA_FAIL;
    if (ret)
    {
        ota_pack->data[1] = ret;
    }
    else
    {
        ota_pack->data[1] = pkg_current >> 8;
        ota_pack->data[2] = pkg_current & 0xff;
    }
    ota_pack->data[3] = pkg_next >> 8;
    ota_pack->data[4] = pkg_next & 0xff;
    get_ota_send_pack_crc(ota_pack);
}

/** 构建OTA状态响应帧，失败时设置ota_state为OTA_STA_FAIL */
static void get_ota_ack_status_pack(cias_ota_pack_t *ota_pack, uint8_t ret)
{
    if(ret != OTA_SUCC)
    {
        g_ota_status.ota_state = OTA_STA_FAIL;
    }
    ota_pack->len1 = OTA_ACK_STATUS_LEN;
    ota_pack->msg_type = MSG_TYPE_OTA_STATUS;
    memset(ota_pack->data, 0, OTA_ACK_PACK_LEN);
    ota_pack->data[0] = g_ota_status.ota_state;
    ota_pack->data[1] = ret;
    get_ota_send_pack_crc(ota_pack);
}

/** 构建中继参数设置响应帧 */
static void get_ota_ack_relay_set_pack(cias_ota_pack_t *ota_pack, uint8_t ret)
{
    ota_pack->len1 = OTA_ACK_RELAY_SET_LEN;
    ota_pack->msg_type = MSG_TYPE_OTA_RELAY_RSP;
    memset(ota_pack->data, 0, OTA_ACK_PACK_LEN);
    ota_pack->data[0] = ret;
    get_ota_send_pack_crc(ota_pack);
}

/**
 * 校验接收帧的CRC
 * 协议转换模式下跳过CRC校验（帧格式不同）
 */
static bool verify_ota_pack(cias_ota_pack_t *ota_pack)
{
    if(g_protocol_cfg_valid && g_ota_status.protocol_convert_enable)
    {
        return true;
    }
    uint16_t payload_len = get_ota_pack_payload_len(ota_pack);
    uint16_t crc = crc16_ccitt(0, (uint8_t *)ota_pack, OTA_ACK_PACK_HEAD_LEN);
    if (payload_len)
    {
        crc = crc16_ccitt(crc, ota_pack->data, payload_len);
    }
    if (ota_pack->crc0 != (crc >> 8) || ota_pack->crc1 != (crc & 0xff))
    {
        mprintf("[o] pkt CRC err\r\n");
        return false;
    }
    else
    {
        return true;
    }
}

/**
 * 从空闲队列获取一个buffer
 * 支持ISR和任务两种上下文调用
 * @return buffer指针，NULL表示队列空
 */
uint8_t *get_free_buffer()
{
    BaseType_t ret;
    uint8_t *buffer = NULL;
    BaseType_t xHigherPriorityTaskWoken = pdFALSE;
    if (check_curr_trap())
    {
        ret = xQueueReceiveFromISR(g_freebuffer_queue, &buffer, &xHigherPriorityTaskWoken);
        portYIELD_FROM_ISR(xHigherPriorityTaskWoken);
    }
    else
    {
        ret = xQueueReceive(g_freebuffer_queue, &buffer, portMAX_DELAY);
    }
    if (ret == pdTRUE)
    {
        return buffer;
    }
    else
    {
        UBaseType_t tmp = uxQueueMessagesWaitingFromISR(g_freebuffer_queue);
        return NULL;
    }
}

/**
 * 回收buffer到空闲队列
 * 清零后放回，供下一次接收使用
 */
static void recycle_full_buffer(uint8_t *buffer)
{
    BaseType_t ret;
    BaseType_t xHigherPriorityTaskWoken = pdFALSE;
    memset(buffer, 0, OTA_BUFFER_SIZE);
    if (check_curr_trap())
    {
        ret = xQueueSendFromISR(g_freebuffer_queue, &buffer, &xHigherPriorityTaskWoken);
        portYIELD_FROM_ISR(xHigherPriorityTaskWoken);
    }
    else
    {
        ret = xQueueSend(g_freebuffer_queue, &buffer, portMAX_DELAY);
    }
    if(ret != pdTRUE)
    {
    }
}

/** 将ISR中接收到的完整帧提交到满队列，供ota_main_task处理 */
void submit_packet_buffer(cias_ota_pack_t *buffer)
{
    BaseType_t rst;
    BaseType_t xHigherPriorityTaskWoken = pdFALSE;
    if (check_curr_trap())
    {
        rst = xQueueSendFromISR(g_busybuffer_queue, buffer, &xHigherPriorityTaskWoken);
        portYIELD_FROM_ISR(pdFALSE);
    }
    else
    {
        rst = xQueueSend(g_busybuffer_queue, buffer, portMAX_DELAY);
    }
    if (rst == pdTRUE)
    {
        buffer->data = NULL;
    }
}

/**
 * OTA超时回调
 * 超时后重发上一条响应帧，超过重试次数则复位
 * 特殊处理: OTA_CRC_ERR/OTA_PARTATION原因下必须升级成功才能运行，无限重试
 */
static void ota_timer_callback()
{
    mprintf("[o] timeout retry=%d\r\n", g_ota_retry_time+1);
    // 收到OTA结束消息，超时时间自动重启
    if(g_ota_status.ota_state == OTA_STA_SUC || g_ota_status.ota_state == OTA_STA_FAIL)
    {
        dpmu_software_reset_system_config();
    }
    if (++g_ota_retry_time >= OTA_RETRY_TIME)
    {
        if(g_ota_status.ota_reason != OTA_CRC_ERR && g_ota_status.ota_reason != OTA_PARTATION)
        {
            if (g_ota_status.ota_reason == OTA_HOST_REQ)
            {
                write_ota_mcu_status(OTA_STA_FAIL);
            }
            _delay_10us_240M(20000);
            dpmu_software_reset_system_config();
        }
        else
        {
            // 已经在升级流程，超时时间自动重启系统
            if(g_ota_status.ota_state != OTA_STA_WAITING)
            {
                _delay_10us_240M(20000);
                dpmu_software_reset_system_config();
            }
        }
    }
    vmup_send_ota_packet_to_host(&g_ota_ack_pack);
}

/**
 * 从Flash加载OTA协议转换配置
 * 配置存储在usercode1末尾1KB区域，包含帧格式定义和命令映射
 * 使用TLV格式逐字段解析，不依赖结构体内存布局
 * @return 0成功, 其他为OTA_ERR_CONFIG_*错误码
 */
static uint8_t load_ota_protocol_convert_config(void)
{
    partition_table_t *partition_table = pvPortMalloc(sizeof(partition_table_t));
    if (!partition_table)
        return OTA_ERR_CONFIG_MALLOC;

    post_ota_read_flash((char *)partition_table, FILECONFIG_SPIFLASH_START_ADDR, sizeof(partition_table_t));

    uint32_t usercode1_end = partition_table->user_code1_offset + partition_table->user_code1_size;
    uint32_t config_addr = usercode1_end - OTA_CONFIG_SIZE;

    vPortFree(partition_table);

    uint8_t *config_buf = pvPortMalloc(OTA_CONFIG_SIZE);
    if (!config_buf)
        return OTA_ERR_CONFIG_MALLOC;

    post_ota_read_flash((char *)config_buf, config_addr, OTA_CONFIG_SIZE);

    updater_header_t *header = (updater_header_t *)config_buf;

    if (header->magic_number != OTA_CONFIG_MAGIC_NUMBER)
    {
        vPortFree(config_buf);
        return OTA_ERR_CONFIG_MAGIC;
    }

    if (header->effective_data_length == 0 || header->effective_data_length > (OTA_CONFIG_SIZE - 8))
    {
        vPortFree(config_buf);
        return OTA_ERR_CONFIG_LENGTH;
    }

    uint16_t calc_crc = crc16_ccitt(0, config_buf + 8, header->effective_data_length);
    if (calc_crc != header->crc16)
    {
        vPortFree(config_buf);
        return OTA_ERR_CONFIG_CRC;
    }

    g_protocol_cfg_valid = true;

    /* 安全的TLV逐字段解析: 不依赖结构体内存布局 */
    updater_header_t *cfg = &g_protocol_convert_config.header;
    memcpy(cfg, config_buf, sizeof(updater_header_t));

    uint8_t *tlv_ptr = config_buf + sizeof(updater_header_t);
    uint8_t *tlv_end = config_buf + 8 + header->effective_data_length;

    memset(&g_protocol_convert_config.frame_config, 0, sizeof(visual_frame_config_t));

    int valid_idx = 0;
    for (int i = 0; i < FRAME_ROW_COUNT && tlv_ptr + 2 <= tlv_end; i++)
    {
        uint8_t field_type = tlv_ptr[0];
        uint8_t field_len = tlv_ptr[1];

        if (field_len > 16)
            break;

        if (field_type != 0 && (field_len != 0 || field_type == FIELD_DATA))
        {
            g_protocol_convert_config.frame_config.rows[valid_idx].type = field_type;
            g_protocol_convert_config.frame_config.rows[valid_idx].length = field_len;
            if (tlv_ptr + 2 + field_len <= tlv_end)
            {
                memcpy(g_protocol_convert_config.frame_config.rows[valid_idx].content, tlv_ptr + 2, field_len);
            }
            valid_idx++;
        }

        tlv_ptr += 2 + field_len;
    }
    g_valid_row_count = valid_idx;

    uint16_t calc_data_offset = 0;
    for (int i = 0; i < valid_idx; i++)
    {
        if (g_protocol_convert_config.frame_config.rows[i].type == FIELD_DATA)
            break;
        calc_data_offset += g_protocol_convert_config.frame_config.rows[i].length;
    }
    g_protocol_convert_config.data_offset = calc_data_offset;

    uint8_t *field_ptr = tlv_ptr;
    if (field_ptr + 2 <= tlv_end)
    {
        g_protocol_convert_config.frame_type_convert_enable = field_ptr[0];
        g_protocol_convert_config.frame_type_length = field_ptr[1];
        field_ptr += 2;
    }

    uint8_t *cmd_ptr = field_ptr;
    uint8_t ft_len = g_protocol_convert_config.frame_type_length;
    if (ft_len > 0 && ft_len <= 16)
    {
        uint16_t avail = (tlv_end > cmd_ptr) ? (uint16_t)(tlv_end - cmd_ptr) : 0;
        int cmd_count = avail / ft_len;
        if (cmd_count > CMD_MAX_COUNT)
            cmd_count = CMD_MAX_COUNT;
        for (int i = 0; i < cmd_count; i++)
        {
            memcpy(g_protocol_convert_config.protocol_commands[i], cmd_ptr + i * ft_len, ft_len);
        }
    }

    vPortFree(config_buf);

    g_ota_status.protocol_convert_enable = cfg->protocol_convert_enable;

    if (cfg->ota_uart_port <= 2)
    {
        g_ota_status.protocol_uart_port = HAL_UART0_BASE + cfg->ota_uart_port * 0x1000;
    }
    else
    {
        g_ota_status.protocol_uart_port = UART_PROTOCOL_NUMBER;
    }

    if (cfg->ota_default_baud >= UART_BaudRate2400 && cfg->ota_default_baud <= UART_BaudRate3M)
    {
        g_ota_status.protocol_uart_baud = (UART_BaudRate)cfg->ota_default_baud;
    }
    else
    {
        g_ota_status.protocol_uart_baud = UART_PROTOCOL_BAUDRATE;
    }

    mprintf("[o] proto cfg: en=%d port=0x%x baud=%d\r\n",
            g_ota_status.protocol_convert_enable,
            g_ota_status.protocol_uart_port,
            g_ota_status.protocol_uart_baud);
    return 0;
}

/**
 * 初始化OTA任务资源
 * 创建超时定时器、空闲/满buffer队列，加载协议转换配置
 */
static void ota_main_task_init()
{
    write_ota_mcu_status(OTA_STA_WAITING);
    g_ota_status.ota_state = OTA_STA_WAITING;
    g_ota_status.ota_uart_baud = 0;
    g_ota_status.enable_check_soft_ver = true;
    g_ota_status.enable_check_hard_ver = true;
    g_ota_status.enable_check_pid = true;
    g_ota_status.enable_check_chip_type = true;
    g_ota_status.enable_check_flash_size = true;
    g_ota_status.enable_check_part_ver = false;

    // 初始化协议转换配置
    memset(&g_protocol_convert_config, 0, sizeof(ota_protocol_convert_config_t));
    g_ota_status.protocol_convert_enable = 0;
    g_ota_status.protocol_uart_port = UART_PROTOCOL_NUMBER;
    g_ota_status.protocol_uart_baud = UART_PROTOCOL_BAUDRATE;

    uint8_t ret = load_ota_protocol_convert_config();
    if (ret != 0)
        mprintf("[o] cfg load fail %d\r\n", ret);

    g_ota_timer = xTimerCreate("ota_timer", pdMS_TO_TICKS(OTA_TIMOUT * 1000), pdTRUE, (void *)0, ota_timer_callback);
    uint8_t *buffer_pool = pvPortMalloc(OTA_BUFFER_COUNT * OTA_BUFFER_SIZE); // 接收buffer池
    if (buffer_pool == NULL)
    {
        CI_ASSERT(0, "recv buffer malloc erro\n");
    }
    memset(buffer_pool, 0, OTA_BUFFER_COUNT * OTA_BUFFER_SIZE);
    // 空闲队列只传输buffer池地址
    g_freebuffer_queue = xQueueCreate(OTA_BUFFER_COUNT, sizeof(uint8_t *));
    // 忙碌队列只传输帧信息，有效数据使用指针，减少拷贝开销
    g_busybuffer_queue = xQueueCreate(OTA_BUFFER_COUNT, sizeof(cias_ota_pack_t));
    if (g_freebuffer_queue != NULL)
    {
        // buffer放入空闲队列
        for (uint8_t i = 0; i < OTA_BUFFER_COUNT; i++)
        {
            uint8_t *buf = buffer_pool + i * OTA_BUFFER_SIZE;
            xQueueSend(g_freebuffer_queue, &buf, portMAX_DELAY);
        }
    }
    return;
}

/**
 * 唤醒词模式首包处理: 解析备份格式头 backup_header_t 并初始化写入目标
 * 校验头 → 更新备份分区表 → 使能头中分区 → 写入首包剩余数据
 * 失败时在内部发送响应帧
 * @param payload_len 首包负载数据长度（去除包序号头）
 * @param recv_pkg 首包包序号
 * @return OTA_SUCC成功, 失败时为错误码（传导至END判断升级结果）
 */
static ota_err_t handle_wakeup_first_packet(uint16_t payload_len, uint16_t recv_pkg)
{
    backup_header_t *hdr = (backup_header_t *)&ota_recv_pack.data[2];
    if (hdr->magic[0] != 'o' || hdr->magic[1] != 't' || hdr->magic[2] != 'a' || hdr->count == 0 || hdr->count > 5)
    {
        mprintf("[o] combined header err: cnt=%d\r\n", hdr->count);
        get_ota_ack_status_pack(&g_ota_ack_pack, OTA_ERR_HEAD_CRC);
        vmup_send_ota_packet_to_host(&g_ota_ack_pack);
        return OTA_ERR_HEAD_CRC;
    }

    uint32_t hdr_size = sizeof(backup_header_t) - (6 - hdr->count) * sizeof(backup_entry_t);
    if (payload_len <= hdr_size)
    {
        mprintf("[o] combined first pkt too short %d\r\n", payload_len);
        get_ota_req_firmware_pack(&g_ota_ack_pack, OTA_ERR_FIRMWARE_SIZE, recv_pkg, 0);
        vmup_send_ota_packet_to_host(&g_ota_ack_pack);
        return OTA_ERR_FIRMWARE_SIZE;
    }

    // 校验并更新备份分区表
    ota_err_t result = update_backup_pt_from_header(hdr);
    if (result != OTA_SUCC)
    {
        get_ota_ack_status_pack(&g_ota_ack_pack, result);
        vmup_send_ota_packet_to_host(&g_ota_ack_pack);
        return result;
    }

    // 按头中的分区id使能对应分区后切换写入目标
    for (int i = 0; i < hdr->count; i++)
    {
        uint8_t *enable = get_partition_enable(hdr->entries[i].id);
        if (enable)
            *enable = 1;
    }
    set_ota_next_partition();

    // 跳过头，写入首包剩余数据
    uint8_t *data_ptr = (uint8_t *)hdr + hdr_size;
    uint32_t data_len = payload_len - hdr_size;
    if (data_len > 0)
        result = write_ota_data(data_ptr, data_len);

    g_ota_status.combined_header_parsed = 1;

    if (result == OTA_SUCC)
    {
        uint16_t next = g_ota_status.next_request_pkg ? g_ota_status.next_request_pkg : recv_pkg + 1;
        get_ota_req_firmware_pack(&g_ota_ack_pack, OTA_SUCC, recv_pkg, next);
    }
    else
    {
        get_ota_req_firmware_pack(&g_ota_ack_pack, result, 0, 0);
        clear_ota_resume_info();
    }
    vmup_send_ota_packet_to_host(&g_ota_ack_pack);
    return result;
}

/**
 * OTA主任务
 * 从满队列接收帧，按消息类型分发处理:
 *   VER_PARM_SET → 版本校验
 *   START → 初始化升级（正常/续传/唤醒词模式）
 *   FIRMWARE → 写入Flash（含唤醒词模式头解析和断点续传首包跳过逻辑）
 *   END → 更新分区表
 *   RELAY_* → 中继透传
 * 每帧处理完后回收buffer
 */
void ota_main_task(void *pvParameter)
{
    // OTA相关初始化
    BaseType_t ret = pdFALSE;
    ota_err_t result = OTA_SUCC;
    uint8_t repeat_count = 0;
    uint16_t payload_len;
    uint16_t pkg_current = 0xffff;
    g_ota_status.ota_reason = *(uint8_t *)pvParameter;
    //初始化队列、定时器
    ota_main_task_init();
    vmup_port_hw_ota_init(g_ota_status.protocol_uart_baud);
    //有备份时校验备份内容有效性
    if (OTA_BACKUP_EN && g_ota_status.ota_reason == OTA_HOST_REQ && !check_all_backup_valid())
    {
        g_ota_status.ota_state = OTA_STA_FAIL;
        init_ota_ack_pack(&g_ota_ack_pack);
        vmup_send_ota_packet_to_host(&g_ota_ack_pack);
        vTaskDelay(pdMS_TO_TICKS(50));
        dpmu_software_reset_system_config();
    }
    // 初始化响应，上报OTA状态到主端
    init_ota_ack_pack(&g_ota_ack_pack);
    vmup_send_ota_packet_to_host(&g_ota_ack_pack);
    xTimerStart(g_ota_timer, 0);

    while (1)
    {
        ret = xQueueReceive(g_busybuffer_queue, &ota_recv_pack, portMAX_DELAY);
        if (ret == pdTRUE)
        {
            if (!verify_ota_pack(&ota_recv_pack))
            {
                recycle_full_buffer(ota_recv_pack.data);
                continue;
            }
            if (ota_recv_pack.msg_type != MSG_TYPE_OTA_RELAY_UPLINK)
            {
                g_ota_retry_time = 0;
            }
            if (g_ota_timer)
            {
                xTimerReset(g_ota_timer, 0);
            }
            switch (ota_recv_pack.msg_type)
            {
            case MSG_TYPE_OTA_VER_PARM_SET:
            {
                // mprintf("OTA MSG_TYPE_OTA_VER_PARM_SET\r\n");
                uint8_t ota_version_local[4];
                result = parse_and_check_ota_ver_param(ota_recv_pack.data, ota_version_local);
                get_ota_ver_param_ack_pack(&g_ota_ack_pack, result, ota_version_local);
                vmup_send_ota_packet_to_host(&g_ota_ack_pack);
                break;
            }
            case MSG_TYPE_OTA_START:
            {
                static bool set_flag = false;
                // 首次收到START且配置了OTA波特率时，切换UART波特率
                if (g_ota_status.ota_uart_baud && !set_flag)
                {
                    vmup_port_hw_ota_init(g_ota_status.ota_uart_baud);
                    set_flag = true;
                    vTaskDelay(100);
                }
                // data[0]==0: CI语音端OTA, ==2: 唤醒词升级, 其他: 下挂设备OTA
                if (ota_recv_pack.data[0] == 2)
                    g_ota_status.ota_state = OTA_STA_WAKEUP;
                else
                    g_ota_status.ota_state = ota_recv_pack.data[0] == 0 ? OTA_STA_CI : OTA_STA_DEV;
                get_ota_ack_status_pack(&g_ota_ack_pack, OTA_SUCC);
                vmup_send_ota_packet_to_host(&g_ota_ack_pack);

                if(g_ota_status.ota_state == OTA_STA_CI || g_ota_status.ota_state == OTA_STA_WAKEUP)
                {
                    write_ota_mcu_status(g_ota_status.ota_state);
                    vTaskDelay(100);
                    if (g_ota_status.ota_state == OTA_STA_WAKEUP)
                    {
                        // 唤醒词升级: 清零状态，等待首包解析备份格式头（不支持断点续传）
                        init_ota_combined_mode();
                        get_ota_req_firmware_pack(&g_ota_ack_pack, OTA_SUCC, 0, 0);
                    }
                    else
                    {
                        // 备份启用时由备份机制保证可回滚，无需断点续传
                        if (OTA_BACKUP_EN)
                        {
                            clear_ota_resume_info();
                        }
#if OTA_SKIP_UNNEED_PACK
                        else
                        {
                            // 无备份模式：尝试断点续传（连续模式不支持断点续传，总是全新升级）
                            ota_resume_info_t bp_info;
                            load_ota_resume_info(&bp_info);
                            if (bp_info.pkt_data_size > 0)
                            {
                                g_ota_status.pkt_data_size = bp_info.pkt_data_size;
                                g_ota_status.partition_in_file = bp_info.partition_in_file;
                                init_ota_partition_from_status();
                                check_ota_resume_partitions();
                                set_ota_next_partition();
                                mprintf("[o] resume pkg=%d\r\n", g_ota_status.next_request_pkg);
                                get_ota_req_firmware_pack(&g_ota_ack_pack, OTA_SUCC,
                                    g_ota_status.next_request_pkg, g_ota_status.next_request_pkg);
                                vmup_send_ota_packet_to_host(&g_ota_ack_pack);
                                break;
                            }
                        }
#endif
                        // 全新升级
                        init_ota_partition_status();
                        get_ota_req_firmware_pack(&g_ota_ack_pack, OTA_SUCC, 0, 0);
                    }
                    vmup_send_ota_packet_to_host(&g_ota_ack_pack);
                }
                else
                {
                    write_ota_mcu_status(OTA_STA_DEV);
                }
                break;
            }
            case MSG_TYPE_OTA_FIRMWARE:
            {
                // payload去除2字节包序号头后为实际固件数据长度
                payload_len = get_ota_pack_payload_len(&ota_recv_pack) - OTA_PACK_PALOAD_FIRMWAER_HEAD_LEN;
                uint16_t recv_pkg = ((uint16_t)ota_recv_pack.data[0] << 8) | ota_recv_pack.data[1];

                // 唤醒词模式首包: 解析备份格式头（跳过2B包序号）
                if (g_ota_status.ota_state == OTA_STA_WAKEUP && !g_ota_status.combined_header_parsed)
                {
                    result = handle_wakeup_first_packet(payload_len, recv_pkg);
                    // 记录包号：防止主端在首包处理耗时（含分区擦除）期间超时重发的首包被免检重复写入
                    if (result == OTA_SUCC)
                        pkg_current = recv_pkg;
                    break;
                }

                // 全新升级首包：学习单包大小，跳转到分区表起始包（唤醒词模式不学习，排除）
                if (g_ota_status.pkt_data_size == 0 && g_ota_status.ota_state != OTA_STA_WAKEUP)
                {
                    g_ota_status.pkt_data_size = payload_len;
                    uint16_t pt_pkg = 0x1000 / g_ota_status.pkt_data_size;
                    g_ota_status.next_request_pkg = pt_pkg;
                    mprintf("[o] pkt_size=%d pt_pkg=%d\r\n",
                        g_ota_status.pkt_data_size, pt_pkg);
                    get_ota_req_firmware_pack(&g_ota_ack_pack, OTA_SUCC, recv_pkg, pt_pkg);
                    vmup_send_ota_packet_to_host(&g_ota_ack_pack);
                    break;
                }
                //前4k数据丢弃（唤醒词模式无文件头概念，所有包均为有效数据，不丢弃）
                if(g_ota_status.ota_state != OTA_STA_WAKEUP && recv_pkg * g_ota_status.pkt_data_size < 0x1000)
                {
                    g_ota_status.next_request_pkg++;
                    get_ota_req_firmware_pack(&g_ota_ack_pack, OTA_SUCC, g_ota_status.next_request_pkg - 1, g_ota_status.next_request_pkg);
                    vmup_send_ota_packet_to_host(&g_ota_ack_pack);
                    break;
                }
                // 包序号检查：跳包时用next_request_pkg校验，否则用pkg_current+1
                uint16_t expect = g_ota_status.next_request_pkg ? g_ota_status.next_request_pkg : (pkg_current + 1);
                if (pkg_current != 0xffff && recv_pkg != expect)
                {
                    mprintf("[o] wrong pkg exp=%d got=%d\r\n", expect, recv_pkg);
                    if (repeat_count++ > OTA_RETRY_TIME)
                    {
                        get_ota_ack_status_pack(&g_ota_ack_pack, OTA_ERR_TIME_OUT);
                        vmup_send_ota_packet_to_host(&g_ota_ack_pack);
                        _delay_10us_240M(20000);
                        dpmu_software_reset_system_config();
                    }
                    break;
                }
                else
                {
                    repeat_count = 0;
                    pkg_current = recv_pkg;
                    g_ota_status.next_request_pkg = 0;
                    mprintf("[o] recv pkg %d ", recv_pkg);
                    uint8_t *data_ptr = &ota_recv_pack.data[2];
                    uint32_t data_len = payload_len;
                    // 跳包时包开头可能有前一分区的残余数据，跳过
                    if (g_ota_status.pkt_skip_bytes > 0)
                    {
                        data_ptr += g_ota_status.pkt_skip_bytes;
                        data_len -= g_ota_status.pkt_skip_bytes;
                        g_ota_status.pkt_skip_bytes = 0;
                    }
                    if (data_len > 0)
                    {
                        result = write_ota_data(data_ptr, data_len);
                    }
                }
                if (result == OTA_SUCC)
                {
                    // 跳包：用next_request_pkg，否则顺序请求                    
                    uint16_t next = g_ota_status.next_request_pkg ? g_ota_status.next_request_pkg : pkg_current + 1;
                    get_ota_req_firmware_pack(&g_ota_ack_pack, result, pkg_current, next);
                }
                else
                {
                    get_ota_req_firmware_pack(&g_ota_ack_pack, result, 0, 0);
                    clear_ota_resume_info();
                }
                vmup_send_ota_packet_to_host(&g_ota_ack_pack);
                break;
            }
            case MSG_TYPE_OTA_RELAY_SET:
            {
                // mprintf("OTA MSG_TYPE_OTA_RELAY_SET\r\n");
                uint32_t uart_addr = 0;
                g_ota_status.dev_uart_num = ota_recv_pack.data[0];
                g_ota_status.dev_uart_baud = ota_recv_pack.data[1] << 24 | ota_recv_pack.data[2] << 16 | ota_recv_pack.data[3] << 8 | ota_recv_pack.data[4];
                uart_addr = g_ota_status.dev_uart_num * 0x1000 + HAL_UART0_BASE;
                mprintf("[o] relay: u=%d baud=%d\r\n", g_ota_status.dev_uart_num, g_ota_status.dev_uart_baud);
                if (uart_addr != g_ota_status.protocol_uart_port && g_ota_status.dev_uart_num < 3 && 
                    g_ota_status.dev_uart_baud > UART_BaudRate9600 && g_ota_status.dev_uart_baud <= UART_BaudRate3M)
                {
                    vmup_port_hw_ota_relay_init(uart_addr, g_ota_status.dev_uart_baud);
                    vTaskDelay(100);
                    get_ota_ack_relay_set_pack(&g_ota_ack_pack, OTA_STA_SUC);
                }
                else
                {
                    get_ota_ack_relay_set_pack(&g_ota_ack_pack, OTA_STA_FAIL);
                }
                vmup_send_ota_packet_to_host(&g_ota_ack_pack);
                break;
            }
            case MSG_TYPE_OTA_RELAY_DOWNLINK: // 中继下发
            {
                // mprintf("OTA MSG_TYPE_OTA_RELAY_DOWNLINK\r\n");
                vmup_send_ota_packet_to_dev(&ota_recv_pack);
                break;
            }
            case MSG_TYPE_OTA_RELAY_UPLINK: // 中继上报
            {               
                // mprintf("OTA MSG_TYPE_OTA_RELAY_UPLINK\r\n");
                vmup_send_ota_packet_to_host(&ota_recv_pack);
                break;
            }
            case MSG_TYPE_OTA_END:
            {
                // 收到OTA结束消息，更新分区表然后复位系统
                ret = updata_partition_table(result);
                clear_ota_resume_info();
                mprintf("[o] upgrade %s r=%d\r\n", ret ? "ok" : "fail", result);
                g_ota_status.ota_state = ret ? OTA_STA_SUC : OTA_STA_FAIL;
                write_ota_mcu_status(g_ota_status.ota_state);
                get_ota_ack_status_pack(&g_ota_ack_pack, result);
                vmup_send_ota_packet_to_host(&g_ota_ack_pack);
                vTaskDelay(pdMS_TO_TICKS(500));
                dpmu_software_reset_system_config();
                break;
            }
            default:
                break;
            }
        }
        recycle_full_buffer(ota_recv_pack.data);
    }
}