#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include "sdk_default_config.h"
#include "voice_module_uart_protocol.h"
#include "ota_config.h"
#include "crc.h"

#define TIMEOUT_ONE_PACKET_INTERVAL (1000) /*ms, in this code, it should be bigger than portTICK_PERIOD_MS */

static cias_ota_pack_t g_ota_host_pack; // 接收主端pack
static cias_ota_pack_t g_ota_dev_pack;  // 接收dev pack
static uint32_t g_ota_relay_uart;       // ota dev串口addr

// 协议转换相关全局变量
ota_protocol_convert_config_t g_protocol_convert_config; // 从flash读取的帧配置
bool g_protocol_cfg_valid = false;                       // 配置是否有效
extern ota_status_t g_ota_status;                        // OTA状态(含串口/波特率/使能)

// 用户协议处理相关变量
static uint8_t g_user_rev_buffer[OTA_BUFFER_SIZE]; // 接收缓冲区
static uint16_t g_user_rev_count = 0;              // 已接收字节总数
static int g_current_row = 0;                      // 当前处理的帧行索引
static int g_byte_in_row = 0;                      // 当前行内已接收字节数
static uint32_t g_data_len = 0;                    // 数据字段长度(由帧长解析)
static uint8_t g_user_frame_type_value[16];        // 帧类型值(最多16字节)
int g_valid_row_count = 0;                         // 有效字段总数(初始化时计算)

/********************************************************************
 * 协议转换辅助函数
 ********************************************************************/

/* 重置接收状态机: 清空缓冲区和所有字段计数 */
static void reset_recv_state(void)
{
    g_user_rev_count = 0;
    g_current_row = 0;
    g_byte_in_row = 0;
    g_data_len = 0;
    memset(g_user_frame_type_value, 0, sizeof(g_user_frame_type_value));
}

/*
 * 将用户协议帧类型映射为标准OTA帧类型
 * 用于接收方向: 用户自定义帧类型 -> 标准OTA帧类型
 * @param user_type_buf 用户帧类型缓冲区
 */
static uint8_t map_user_type_to_ota_type(const uint8_t *user_type_buf)
{
    if (!g_protocol_convert_config.frame_type_convert_enable)
    {
        return user_type_buf[0];
    }
    // 前6个命令帧类型是主端到语音端
    uint8_t cmd;
    for (cmd = 0; cmd < 6; cmd++)
    {
        if (memcmp(g_protocol_convert_config.protocol_commands[cmd], user_type_buf, g_protocol_convert_config.frame_type_length) == 0)
        {
            break;
        }
    }
    switch (cmd)
    {
    case CMD_VERSION_PARAM_SET:
        return MSG_TYPE_OTA_VER_PARM_SET;
    case CMD_START_OTA:
        return MSG_TYPE_OTA_START;
    case CMD_FIRMWARE_REQ_RSP:
        return MSG_TYPE_OTA_FIRMWARE;
    case CMD_END_OTA:
        return MSG_TYPE_OTA_END;
    case CMD_RELAY_PARAM_SET:
        return MSG_TYPE_OTA_RELAY_SET;
    case CMD_RELAY_DOWNLINK:
        return MSG_TYPE_OTA_RELAY_DOWNLINK;
    default:
        return 0xff; // 非法cmd
    }
}

/*
 * 将标准OTA帧类型映射为用户协议帧类型
 * 用于发送方向: 标准OTA帧类型 -> 用户自定义帧类型
 */
static void map_ota_type_to_user_type(uint8_t ota_type, uint8_t *user_type_buf)
{
    if (!g_protocol_convert_config.frame_type_convert_enable)
    {
        user_type_buf[0] = ota_type;
        return;
    }

    uint8_t cmd_idx = 0xFF;
    switch (ota_type)
    {
    case MSG_TYPE_OTA_STATUS:
        cmd_idx = CMD_OTA_STATUS; // ci->host 状态
        break;
    case MSG_TYPE_OTA_VER_PARM_SET_RSP:
        cmd_idx = CMD_VERSION_PARAM_SET_RSP; // ci->host 响应
        break;
    case MSG_TYPE_OTA_FIRMWARE_REQ:
        cmd_idx = CMD_FIRMWARE_REQ; // ci->host 请求
        break;
    case MSG_TYPE_OTA_RELAY_RSP:
        cmd_idx = CMD_RELAY_RSP;
        break;
    case MSG_TYPE_OTA_RELAY_UPLINK:
        cmd_idx = CMD_RELAY_UPLINK;
        break;
    default:
        return;
    }
    memcpy(user_type_buf, g_protocol_convert_config.protocol_commands[cmd_idx], g_protocol_convert_config.frame_type_length);
}

/*
 * 将用户协议转换为标准OTA协议
 * 接收完成后调用: 解析用户帧 -> 填充标准OTA包结构
 */
static void convert_user_to_ota_protocol(cias_ota_pack_t *ota_pack)
{
    ota_pack->head0 = MSG_OTA_HEAD0;
    ota_pack->head1 = MSG_OTA_HEAD1;

    uint16_t user_data_len = g_data_len;
    if (user_data_len > OTA_BUFFER_SIZE)
    {
        user_data_len = OTA_BUFFER_SIZE;
    }

    uint16_t ota_len = user_data_len + OTA_PACK_PALOAD_HEAD_LEN;
    ota_pack->len0 = ota_len >> 8;
    ota_pack->len1 = ota_len & 0xFF;

    ota_pack->msg_type = map_user_type_to_ota_type(g_user_frame_type_value);

    if (user_data_len > 0 && g_protocol_convert_config.data_offset > 0)
    {
        memcpy(ota_pack->data, &g_user_rev_buffer[g_protocol_convert_config.data_offset], user_data_len);
    }

    ota_pack->tail = MSG_OTA_TAIL;
}

/*
 * 将标准OTA协议转换为用户协议
 * 发送前调用: 标准OTA包 -> 按帧格式组装用户协议帧
 * @return 用户协议帧长度, 0表示转换失败
 */
static uint16_t convert_ota_to_user_protocol(cias_ota_pack_t *ota_pack, uint8_t *out_buf, uint16_t out_buf_size)
{
    if (!g_protocol_cfg_valid || !g_ota_status.protocol_convert_enable)
    {
        return 0;
    }

    frame_row_config_t *rows = g_protocol_convert_config.frame_config.rows;
    uint8_t endian = g_protocol_convert_config.header.protocol_endian;
    uint8_t padding = g_protocol_convert_config.header.data_length_padding;
    uint16_t payload_len = get_ota_pack_payload_len(ota_pack);
    uint8_t *p = out_buf;
    uint8_t *p_end = out_buf + out_buf_size;
    static uint32_t seq_number = 0;

    for (int i = 0; i < FRAME_ROW_COUNT; i++)
    {
        frame_row_config_t *row = &rows[i];
        if (row->type == 0 || (row->type != FIELD_DATA && row->length == 0))
            continue;

        switch (row->type)
        {
        case FIELD_HEADER:
        case FIELD_TAIL:
        case FIELD_PADDING:
            if (p + row->length > p_end)
                return p - out_buf;
            memcpy(p, row->content, row->length);
            p += row->length;
            break;
        case FIELD_SEQ:
        {
            if (p + row->length > p_end)
                return p - out_buf;
            seq_number++;
            if (endian == 0)
            {
                for (int b = row->length - 1; b >= 0; b--)
                    *p++ = (seq_number >> (b * 8)) & 0xFF;
            }
            else
            {
                for (int b = 0; b < row->length; b++)
                    *p++ = (seq_number >> (b * 8)) & 0xFF;
            }
            break;
        }
        case FIELD_LENGTH:
        {
            if (p + row->length > p_end)
                return p - out_buf;
            uint32_t user_len = payload_len + padding;
            if (endian == 0)
            {
                p[row->length - 1] = user_len & 0xFF;
                if (row->length > 1)
                    p[row->length - 2] = user_len >> 8;
                if (row->length > 2)
                    p[row->length - 3] = user_len >> 16;
                if (row->length > 3)
                    p[row->length - 4] = user_len >> 24;
            }
            else
            {
                p[0] = user_len & 0xFF;
                if (row->length > 1)
                    p[1] = user_len >> 8;
                if (row->length > 2)
                    p[2] = user_len >> 16;
                if (row->length > 3)
                    p[3] = user_len >> 24;
            }
            p += row->length;
            break;
        }
        case FIELD_TYPE:
        {
            if (p + row->length > p_end)
                return p - out_buf;
            map_ota_type_to_user_type(ota_pack->msg_type, p);
            p += row->length;
            break;
        }
        case FIELD_DATA:
            if (payload_len > 0 && p + payload_len <= p_end)
            {
                memcpy(p, ota_pack->data, payload_len);
                p += payload_len;
            }
            break;

        case FIELD_CRC:
        {
            if (p + row->length > p_end)
                return p - out_buf;
            uint16_t crc = crc16_ccitt(0, out_buf, p - out_buf);
            if (endian == 0)
            {
                p[0] = crc >> 8;
                if (row->length > 1)
                    p[1] = crc & 0xFF;
            }
            else
            {
                p[0] = crc & 0xFF;
                if (row->length > 1)
                    p[1] = crc >> 8;
            }
            p += row->length;
            break;
        }
        default:
            break;
        }
    }

    return p - out_buf;
}

/*
 * 用户协议接收状态机处理（按行逐字段）
 * 帧结构: rows[0]帧头 -> rows[1]占位符 -> ... -> rows[N]帧尾
 * 逐字段接收: 帧头逐字节校验, 占位符接收后可选校验,
 *             帧长解析数据长度, 数据按长度接收, CRC即时校验, 帧尾逐字节校验
 */
static void vmup_receive_user_packet(uint8_t receive_char)
{
    if (g_user_rev_count >= OTA_BUFFER_SIZE)
    {
        reset_recv_state();
        return;
    }

    g_user_rev_buffer[g_user_rev_count++] = receive_char;

    if (g_current_row >= g_valid_row_count)
    {
        reset_recv_state();
        return;
    }

    frame_row_config_t *row = &g_protocol_convert_config.frame_config.rows[g_current_row];
    if (row->type == FIELD_DATA && g_data_len == 0)
    {
        g_current_row++;
        g_byte_in_row = 0;
        row = &g_protocol_convert_config.frame_config.rows[g_current_row];
    }

    g_byte_in_row++;
    switch (row->type)
    {
    case FIELD_HEADER:
        if (receive_char != row->content[g_byte_in_row - 1])
        {
            reset_recv_state();
            return;
        }
        if (g_byte_in_row >= row->length)
        {
            g_current_row++;
            g_byte_in_row = 0;
        }
        break;
    case FIELD_PADDING:
    case FIELD_SEQ:
        if (g_byte_in_row >= row->length)
        {
            g_current_row++;
            g_byte_in_row = 0;
        }
        break;
    case FIELD_DATA:
        if (g_byte_in_row >= g_data_len)
        {
            g_current_row++;
            g_byte_in_row = 0;
        }
        break;
    case FIELD_LENGTH:
        if (g_protocol_convert_config.header.protocol_endian == 0)
        {
            g_data_len |= receive_char << (row->length - g_byte_in_row) * 8;
        }
        else
        {
            g_data_len |= receive_char << (g_byte_in_row - 1) * 8;
        }
        if (g_byte_in_row >= row->length)
        {
            if (g_data_len > g_protocol_convert_config.header.data_length_padding)
            {
                g_data_len -= g_protocol_convert_config.header.data_length_padding;
            }
            else
            {
                g_data_len = 0;
            }
            if (g_user_rev_count + g_data_len > OTA_BUFFER_SIZE)
            {
                mprintf("frame too long\r\n");
                reset_recv_state();
                return;
            }
            g_current_row++;
            g_byte_in_row = 0;
        }
        break;
    case FIELD_TYPE:
        g_user_frame_type_value[g_byte_in_row - 1] = receive_char;
        if (g_byte_in_row >= row->length)
        {
            g_current_row++;
            g_byte_in_row = 0;
        }
        break;
    case FIELD_CRC:
        if (g_byte_in_row >= 2)
        {
            // 校验CRC 支持2字节CRC
            uint16_t crc_offset = g_user_rev_count - 2;
            uint16_t calc_crc = crc16_ccitt(0, g_user_rev_buffer, crc_offset);
            uint16_t recv_crc = 0;
            if (g_protocol_convert_config.header.protocol_endian == 0)
            {
                recv_crc = receive_char | (g_user_rev_buffer[crc_offset] << 8);
            }
            else
            {
                recv_crc = (receive_char << 8) | g_user_rev_buffer[crc_offset];
            }
            if (calc_crc != recv_crc)
            {
                mprintf("vmup crc err\r\n");
                reset_recv_state();
                return;
            }
            g_current_row++;
            g_byte_in_row = 0;
            if (g_current_row >= g_valid_row_count)
            {
                if (g_ota_host_pack.data == NULL)
                {
                    g_ota_host_pack.data = get_free_buffer();
                    if (g_ota_host_pack.data == NULL)
                    {
                        reset_recv_state();
                        return;
                    }
                }
                convert_user_to_ota_protocol(&g_ota_host_pack);
                submit_packet_buffer(&g_ota_host_pack);
                reset_recv_state();
            }
        }
        break;
    case FIELD_TAIL:
        if (receive_char != row->content[g_byte_in_row - 1])
        {
            reset_recv_state();
            return;
        }

        if (g_byte_in_row >= row->length)
        {
            if (g_ota_host_pack.data == NULL)
            {
                g_ota_host_pack.data = get_free_buffer();
                if (g_ota_host_pack.data == NULL)
                {
                    reset_recv_state();
                    return;
                }
            }
            convert_user_to_ota_protocol(&g_ota_host_pack);
            submit_packet_buffer(&g_ota_host_pack);
            reset_recv_state();
        }
        break;
    default:
        reset_recv_state();
        break;
    }
}

/********************************************************************
 * 接收来自主端的OTA报文
 ********************************************************************/
static bool vmup_port_timeout_one_packet(void)
{
    static TickType_t last_ota_time;
    TickType_t now_time;
    TickType_t timeout;

    now_time = xTaskGetTickCountFromISR();

    timeout = (now_time - last_ota_time); /*uint type, so overflow just used - */

    last_ota_time = now_time;

    if (timeout > TIMEOUT_ONE_PACKET_INTERVAL / portTICK_PERIOD_MS) /*also as timeout = timeout*portTICK_PERIOD_MS;*/
    {
        return true;
    }
    else
    {
        return false;
    }
}

static void vmup_receive_ota_packet(uint8_t receive_char)
{
    static uint8_t rev_state = REV_STATE_HEAD0;
    static uint16_t data_rev_count = 0;
    static uint16_t ota_payload_len = 0;

    if (true == vmup_port_timeout_one_packet())
    {
        rev_state = REV_STATE_HEAD0;
        reset_recv_state();
    }

    // 如果协议转换开启且配置有效，使用用户协议接收
    if (g_protocol_cfg_valid && g_ota_status.protocol_convert_enable)
    {
        vmup_receive_user_packet(receive_char);
        return;
    }

    // 获取空闲buffer
    if (g_ota_host_pack.data == NULL)
    {
        g_ota_host_pack.data = get_free_buffer();
        if (g_ota_host_pack.data == NULL)
            return;
    }
    switch (rev_state)
    {
    case REV_STATE_HEAD0:
        if (VMUP_MSG_HEAD_LOW == receive_char)
        {
            rev_state = REV_STATE_HEAD1;
        }
        else
        {
            rev_state = REV_STATE_HEAD0;
        }
        break;
    case REV_STATE_HEAD1:
        if (MSG_OTA_HEAD1 == receive_char)
        {
            rev_state = REV_STATE_LENGTH0;
            g_ota_host_pack.head0 = MSG_OTA_HEAD0;
            g_ota_host_pack.head1 = MSG_OTA_HEAD1;
        }
        else
        {
            if (VMUP_MSG_HEAD_LOW != receive_char)
            {
                rev_state = REV_STATE_HEAD0;
            }
        }
        break;
    case REV_STATE_LENGTH0:
        g_ota_host_pack.len0 = receive_char;
        rev_state = REV_STATE_LENGTH1;
        break;
    case REV_STATE_LENGTH1:
        g_ota_host_pack.len1 = receive_char;
        rev_state = REV_STATE_TYPE;
        data_rev_count = 0;
        ota_payload_len = get_ota_pack_payload_len(&g_ota_host_pack);
        break;
    case REV_STATE_TYPE:
        g_ota_host_pack.msg_type = receive_char;
        if (!ota_payload_len)
            rev_state = REV_STATE_CKSUM0;
        else
            rev_state = REV_STATE_DATA;
        break;
    case REV_STATE_DATA:
        g_ota_host_pack.data[data_rev_count++] = receive_char;
        if (data_rev_count == ota_payload_len)
        {
            rev_state = REV_STATE_CKSUM0;
        }
        break;
    case REV_STATE_CKSUM0:
        g_ota_host_pack.crc0 = receive_char;
        rev_state = REV_STATE_CKSUM1;
        break;
    case REV_STATE_CKSUM1:
        g_ota_host_pack.crc1 = receive_char;
        rev_state = REV_STATE_TAIL;
        break;
    case REV_STATE_TAIL:
        g_ota_host_pack.tail = receive_char;
        rev_state = REV_STATE_HEAD0;
        if (g_ota_host_pack.tail == MSG_OTA_TAIL)
        {
            submit_packet_buffer(&g_ota_host_pack);
        }
        break;
    default:
        rev_state = REV_STATE_HEAD0;
        break;
    }
}

/********************************************************************
 * 发送到主端的OTA报文
 ********************************************************************/
int vmup_send_ota_packet_to_host(cias_ota_pack_t *msg)
{
    uint8_t *buf = (uint8_t *)msg;
    int i;
    uint16_t payload_len = get_ota_pack_payload_len(msg);
    if (msg == NULL)
    {
        return RETURN_ERR;
    }
    mprintf("[o] send type=%02x len=%d data", msg->msg_type, payload_len);
    // 如果协议转换开启且配置有效，转换为用户协议发送
    if (g_protocol_cfg_valid && g_ota_status.protocol_convert_enable)
    {
        uint8_t *user_buf = pvPortMalloc(OTA_BUFFER_SIZE);
        if (user_buf)
        {
            uint16_t user_len = convert_ota_to_user_protocol(msg, user_buf, OTA_BUFFER_SIZE);
            if (user_len > 0)
            {
                vTaskSuspendAll();
                for (i = 0; i < user_len; i++)
                {
                    UartPollingSenddata((UART_TypeDef *)g_ota_status.protocol_uart_port, user_buf[i]);
                }
                xTaskResumeAll();
                vPortFree(user_buf);
                return RETURN_OK;
            }
            vPortFree(user_buf);
        }
        // 转换失败或内存不足，继续用标准协议发送
    }

    // 打印数据
    for (i = 0; i < payload_len; i++)
    {
        mprintf(" %02x ", msg->data[i]);
    }
    mprintf("\r\n");

    vTaskSuspendAll();
    /*header*/
    for (i = 0; i < OTA_ACK_PACK_HEAD_LEN; i++)
    {
        UartPollingSenddata((UART_TypeDef *)g_ota_status.protocol_uart_port, buf[i]);
    }
    /* data */
    for (i = 0; i < payload_len; i++)
    {
        UartPollingSenddata((UART_TypeDef *)g_ota_status.protocol_uart_port, msg->data[i]);
    }
    buf += 9;
    /*tail*/
    for (i = 0; i < OTA_ACK_PACK_TAIL_LEN; i++)
    {
        UartPollingSenddata((UART_TypeDef *)g_ota_status.protocol_uart_port, buf[i]);
    }
    xTaskResumeAll();
    return RETURN_OK;
}

/*********************************************
 * OTA中断函数回调
 *********************************************/
static void vump_uart_irq_ota_handler(void)
{
    /*发送数据*/
    if (((UART_TypeDef *)g_ota_status.protocol_uart_port)->UARTMIS & (1UL << UART_TXInt))
    {
        UART_IntClear((UART_TypeDef *)g_ota_status.protocol_uart_port, UART_TXInt);
    }
    /*接受数据*/
    if (((UART_TypeDef *)g_ota_status.protocol_uart_port)->UARTMIS & (1UL << UART_RXInt))
    {
        // here FIFO DATA must be read out
        vmup_receive_ota_packet(UART_RXDATA((UART_TypeDef *)g_ota_status.protocol_uart_port));
        UART_IntClear((UART_TypeDef *)g_ota_status.protocol_uart_port, UART_RXInt);
    }

    UART_IntClear((UART_TypeDef *)g_ota_status.protocol_uart_port, UART_AllInt);
}

/*********************************************
 * ota升级的串口配置函数，默认使用原始协议串口和波特率，客户可以修改波特率的配置
 *********************************************/
int vmup_port_hw_ota_init(UART_BaudRate baud)
{
    mprintf("uart init 0x%x %d\r\n", g_ota_status.protocol_uart_port, baud);
    if (HAL_UART0_BASE == g_ota_status.protocol_uart_port)
        __eclic_irq_set_vector(UART0_IRQn, (int32_t)vump_uart_irq_ota_handler);
    else if (HAL_UART1_BASE == g_ota_status.protocol_uart_port)
        __eclic_irq_set_vector(UART1_IRQn, (int32_t)vump_uart_irq_ota_handler);
    else
        __eclic_irq_set_vector(UART2_IRQn, (int32_t)vump_uart_irq_ota_handler);
    UARTInterruptConfig((UART_TypeDef *)g_ota_status.protocol_uart_port, baud);
    return RETURN_OK;
}

/********************************************************************
 * 接收来自dev的OTA报文
 ********************************************************************/
void vmup_receive_ota_dev_packet(uint8_t receive_char)
{
    static uint8_t rev_state = REV_STATE_HEAD0;
    static uint16_t data_rev_count = 0;
    static uint16_t ota_payload_len = 0;

    if (true == vmup_port_timeout_one_packet())
    {
        rev_state = REV_STATE_HEAD0;
    }
    // 获取空闲buffer
    if (g_ota_dev_pack.data == NULL)
    {
        g_ota_dev_pack.data = get_free_buffer();
        if (g_ota_dev_pack.data == NULL)
            return;
    }
    switch (rev_state)
    {
    case REV_STATE_HEAD0:
        if (VMUP_MSG_HEAD_LOW == receive_char)
        {
            rev_state = REV_STATE_HEAD1;
        }
        else
        {
            rev_state = REV_STATE_HEAD0;
        }
        break;
    case REV_STATE_HEAD1:
        if (MSG_OTA_HEAD1 == receive_char)
        {
            rev_state = REV_STATE_LENGTH0;
            g_ota_dev_pack.head0 = MSG_OTA_HEAD0;
            g_ota_dev_pack.head1 = MSG_OTA_HEAD1;
        }
        else
        {
            if (VMUP_MSG_HEAD_LOW != receive_char)
            {
                rev_state = REV_STATE_HEAD0;
            }
        }
        break;
    case REV_STATE_LENGTH0:
        g_ota_dev_pack.len0 = receive_char;
        rev_state = REV_STATE_LENGTH1;
        break;
    case REV_STATE_LENGTH1:
        g_ota_dev_pack.len1 = receive_char;
        rev_state = REV_STATE_TYPE;
        data_rev_count = 0;
        ota_payload_len = get_ota_pack_payload_len(&g_ota_dev_pack);
        break;
    case REV_STATE_TYPE:
        g_ota_dev_pack.msg_type = receive_char;
        if (!ota_payload_len)
            rev_state = REV_STATE_CKSUM0;
        else
            rev_state = REV_STATE_DATA;
        break;
    case REV_STATE_DATA:
        g_ota_dev_pack.data[data_rev_count++] = receive_char;
        if (data_rev_count == ota_payload_len)
        {
            rev_state = REV_STATE_CKSUM0;
        }
        break;
    case REV_STATE_CKSUM0:
        g_ota_dev_pack.crc0 = receive_char;
        rev_state = REV_STATE_CKSUM1;
        break;
    case REV_STATE_CKSUM1:
        g_ota_dev_pack.crc1 = receive_char;
        rev_state = REV_STATE_TAIL;
        break;
    case REV_STATE_TAIL:
        g_ota_dev_pack.tail = receive_char;
        rev_state = REV_STATE_HEAD0;
        if (g_ota_dev_pack.tail == MSG_OTA_TAIL)
        {
            submit_packet_buffer(&g_ota_dev_pack);
        }
        break;
    default:
        rev_state = REV_STATE_HEAD0;
        break;
    }
}

/********************************************************************
 * 发送到dev的OTA报文
 ********************************************************************/
int vmup_send_ota_packet_to_dev(cias_ota_pack_t *msg)
{
    uint8_t *buf = (uint8_t *)msg;
    int i;
    uint16_t payload_len = get_ota_pack_payload_len(msg);
    if (msg == NULL)
    {
        return RETURN_ERR;
    }
    /*header*/
    for (i = 0; i < OTA_ACK_PACK_HEAD_LEN; i++)
    {
        UartPollingSenddata((UART_TypeDef *)g_ota_relay_uart, buf[i]);
    }
    /* data */
    for (i = 0; i < payload_len; i++)
    {
        UartPollingSenddata((UART_TypeDef *)g_ota_relay_uart, msg->data[i]);
    }
    buf += 9;
    /*tail*/
    for (i = 0; i < OTA_ACK_PACK_TAIL_LEN; i++)
    {
        UartPollingSenddata((UART_TypeDef *)g_ota_relay_uart, buf[i]);
    }
    return RETURN_OK;
}

/*********************************************
 * OTA中继中断函数回调
 *********************************************/
static void vump_uart_irq_ota_relay_handler(void)
{
    /*发送数据*/
    if (((UART_TypeDef *)g_ota_relay_uart)->UARTMIS & (1UL << UART_TXInt))
    {
        UART_IntClear((UART_TypeDef *)g_ota_relay_uart, UART_TXInt);
    }
    /*接受数据*/
    if (((UART_TypeDef *)g_ota_relay_uart)->UARTMIS & (1UL << UART_RXInt))
    {
        // here FIFO DATA must be read out
        vmup_receive_ota_dev_packet(UART_RXDATA((UART_TypeDef *)g_ota_relay_uart));
        UART_IntClear((UART_TypeDef *)g_ota_relay_uart, UART_RXInt);
    }

    UART_IntClear((UART_TypeDef *)g_ota_relay_uart, UART_AllInt);
}

/*********************************************
 * OTA中继的串口配置函数，使用协议配置的串口和波特率
 *********************************************/
int vmup_port_hw_ota_relay_init(uint32_t addr, UART_BaudRate baud)
{
    mprintf("relay uart init 0x%x %d\r\n", addr, baud);
    g_ota_relay_uart = addr;
    if (HAL_UART0_BASE == addr)
        __eclic_irq_set_vector(UART0_IRQn, (int32_t)vump_uart_irq_ota_relay_handler);
    else if (HAL_UART1_BASE == addr)
        __eclic_irq_set_vector(UART1_IRQn, (int32_t)vump_uart_irq_ota_relay_handler);
    else
        __eclic_irq_set_vector(UART2_IRQn, (int32_t)vump_uart_irq_ota_relay_handler);
    UARTInterruptConfig((UART_TypeDef *)addr, baud);
    return RETURN_OK;
}
