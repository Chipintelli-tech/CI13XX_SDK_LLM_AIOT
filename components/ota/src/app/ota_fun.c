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
#include "ci130x_dpmu.h"
#include "ci130x_iwdg.h"
#include "ota_config.h"
#include "flash_manage_outside_port.h"
#include "status_share.h"

/**
 * Flash分区布局:
 *   0x6000 ~ 0x7FFF: 主分区表 (partition_table_t)
 *   0x8000 ~ 0x9FFF: 备份分区表 (OTA写入目标，升级完成后同步到主分区表)
 *   0xA000 ~ ...    : user_code1 / user_code2 / asr / dnn / voice / user_file
 *
 * OTA升级流程:
 *   1. 主端发送版本校验 → check_ota_version()
 *   2. 主端发送OTA开始 → init_ota_partition_status() 或续传恢复
 *   3. 主端循环发送固件包 → write_ota_data() 写入Flash
 *      - 首包写入备份分区表，校验通过后初始化升级分区列表
 *      - 后续包按分区顺序写入，分区写满后CRC校验并切换下一分区
 *      - 分区offset/size/crc一致且Flash数据CRC正确时跳过升级
 *   4. 主端发送OTA结束 → updata_partition_table() 将备份分区表同步到主分区表
 *
 * 唤醒词升级流程 (START param=2):
 *   1. 主端发送OTA开始(param=2) → init_ota_combined_mode() 清零升级状态
 *   2. 首包解析备份格式头 backup_header_t → update_backup_pt_from_header()
 *      按头中分区id/size/crc更新备份分区表
 *   3. 按分区id顺序写入分区数据（4字节对齐，同包可跨分区）
 *   4. 主端发送OTA结束 → updata_partition_table() 同步到主分区表
 *
 * 断点续传机制:
 *   - NV仅保存pkt_data_size（单包大小，无法从分区表推导）
 *   - next_request_pkg在启动时由set_ota_next_partition()从分区表计算
 *   - 续传流程: load_ota_resume_info() → init_ota_partition_from_status()
 *     → check_ota_resume_partitions() → set_ota_next_partition()
 *   - 首包确定pkt_data_size时保存到NV，续传时从NV恢复
 *   - 分区CRC校验失败或所有分区完成时清除断点信息
 */

ota_status_t g_ota_status;
 uint32_t g_flash_protect_end;
/* 分区字段在partition_table_t中的偏移（user_code1~user_file，共6个分区）
 * 每个分区字段布局: version(4) + offset(4) + size(4) + crc(4) + status(1) = 17字节
 * 使用数组方式访问分区字段，避免重复的if-else分支
 */
#define PARTITION_COUNT 6
#define PARTITION_FIELD_SIZE sizeof(single_partition_t)

/* 通过索引获取分区表中的分区字段指针，索引0=user_code1, 1=user_code2, ...5=user_file */
static single_partition_t *get_partition_fields(partition_table_t *pt, int index)
{
    return (single_partition_t *)((uint8_t *)&pt->user_code1_version + index * PARTITION_FIELD_SIZE);
}

/**
 * 获取分区在固件文件中的实际大小（与打包工具一致，用相邻分区offset差计算）
 * 最后分区user_file使用size字段
 */
static uint32_t get_firmware_partition_size(partition_table_t *pt, int index)
{
    if (index == PARTITION_COUNT - 1)
    {
        single_partition_t *p = get_partition_fields(pt, index);
        return p->size;
    }
    single_partition_t *p = get_partition_fields(pt, index);
    single_partition_t *p_next = get_partition_fields(pt, index + 1);
    return p_next->addr - p->addr;
}

/* 通过索引获取ota_status_t中对应的enable字段指针（唤醒词模式供协议层设置分区使能） */
uint8_t *get_partition_enable(int index)
{
    switch (index)
    {
    case 0: return &g_ota_status.ota_user_code1_enable;
    case 1: return &g_ota_status.ota_user_code2_enable;
    case 2: return &g_ota_status.ota_asr_enable;
    case 3: return &g_ota_status.ota_dnn_enable;
    case 4: return &g_ota_status.ota_voice_enable;
    case 5: return &g_ota_status.ota_user_file_enable;
    default: return NULL;
    }
}

/**
 * 校验OTA软件版本号
 * 若启用版本检查且与本地版本相同，则拒绝升级（防止重复刷相同固件）
 * @param version 主端发送的3字节版本号
 * @param version_loacl 输出参数: [0]=是否相同标志, [1~3]=本地版本号
 * @return OTA_SUCC可升级, OTA_ERR_SOFTVER版本相同拒绝
 */
uint8_t check_ota_version(uint8_t *version, uint8_t *version_loacl)
{
    partition_table_t *partition_table = pvPortMalloc(sizeof(partition_table_t));
    if (!partition_table)
        CI_ASSERT(0,"check_ota_version partition_table malloc failed\n");
    post_ota_read_flash(partition_table, FILECONFIG_SPIFLASH_START_ADDR, sizeof(partition_table_t));
    version_loacl[1] = (partition_table->soft_ware_version >> 16) & 0xff;
    version_loacl[2] = (partition_table->soft_ware_version >> 8) & 0xff;
    version_loacl[3] =  partition_table->soft_ware_version & 0xff;
    vPortFree(partition_table);

    if (g_ota_status.enable_check_soft_ver && memcmp(version, &version_loacl[1], 3) == 0)
    {
        mprintf("[o] soft ver same, reject\r\n");
        version_loacl[0] = 0x01;
        return OTA_ERR_SOFTVER;
    }
    else 
    {
        mprintf("[o] soft ver ok\r\n");
        version_loacl[0] = 0x00;
        return OTA_SUCC;
    }
}

/** 读取本地软件版本号（3字节，从主分区表） */
void get_ota_soft_version(uint8_t *version)
{
    partition_table_t *partition_table = pvPortMalloc(sizeof(partition_table_t));
    if (!partition_table)
        CI_ASSERT(0,"get_ota_soft_version partition_table malloc failed\n");
    post_ota_read_flash(partition_table, FILECONFIG_SPIFLASH_START_ADDR, sizeof(partition_table_t));
    version[0] = (partition_table->soft_ware_version >> 16) & 0xff;
    version[1] = (partition_table->soft_ware_version >> 8) & 0xff;
    version[2] = partition_table->soft_ware_version & 0xff;
    vPortFree(partition_table);
}

/** 使用CRC16-CCITT计算指定Flash区域的CRC */
static uint16_t get_partition_crc(uint32_t partition_addr, uint32_t partition_size)
{
    uint16_t crc = 0;
    uint32_t offset = 0;
    char *read_buf_for_ota = pvPortMalloc(OTA_CHECK_LENGTH);
    if (!read_buf_for_ota)
    {
        mprintf("[o] malloc erro line:%d\r\n",__LINE__);
        vTaskDelay(pdMS_TO_TICKS(50));
        dpmu_software_reset_system_config();
    }
    while(offset < partition_size)
    {
        uint32_t read_len = partition_size - offset;
        read_len = read_len > OTA_CHECK_LENGTH ? OTA_CHECK_LENGTH:read_len;
        memset(read_buf_for_ota, 0, OTA_CHECK_LENGTH);
        post_ota_read_flash(read_buf_for_ota, partition_addr + offset, read_len);
        crc = crc16_ccitt(crc, read_buf_for_ota, read_len);
        offset += read_len;
    }
    vPortFree(read_buf_for_ota);
    return crc;
}

/** 将分区大小向上对齐到4K边界（Flash擦除最小单位为4K） */
static uint32_t get_erase_partition_size(uint32_t size)
{
    uint32_t earse_page = size/ERASE_4K;
    if (size%ERASE_4K)
        earse_page ++;
    return (earse_page*ERASE_4K);
}

/**
 * 计算分区表的校验和
 * 计算时将所有status字段统一为标准值（0xF0/0xFF/0x00），确保不同status的分区表产生相同校验和
 * 这样升级过程中status变化不会导致校验和不匹配
 * 与 SDK 的 get_partition_table_crc 逻辑一致，但本组件需要独立维护的版本
 */
static uint16_t get_ota_partition_table_crc(partition_table_t *partition_table)
{
    int len = sizeof(partition_table_t) - 2;
    uint16_t sum = 0;
    // 保存原始status，统一为标准值后计算校验和，确保不同status产生相同校验和
    uint8_t orig_status[PARTITION_COUNT];
    uint8_t std_status[PARTITION_COUNT] = {0xF0, 0xFF, 0, 0, 0, 0};
    for (int i = 0; i < PARTITION_COUNT; i++)
    {
        single_partition_t *part = get_partition_fields(partition_table, i);
        orig_status[i] = part->status;
        part->status = std_status[i];
    }
    // user_code2的status标准值取决于FirmwareFormatVer
    if (partition_table->FirmwareFormatVer == 1)
        get_partition_fields(partition_table, 1)->status = 0xF0;

    for(int i = 0; i < len; i++)
    {
        sum += ((uint8_t*)partition_table)[i];
    }
    for (int i = 0; i < PARTITION_COUNT; i++)
    {
        get_partition_fields(partition_table, i)->status = orig_status[i];
    }
    return sum;
}

/**
 * 用主分区表恢复备份分区表
 * 当备份分区表损坏但主分区表有效时，将主分区表内容复制到备份分区表位置
 */
static void recover_partition_table_bak()
{
    partition_table_t *partition_table = pvPortMalloc(sizeof(partition_table_t));
    if (!partition_table)
        CI_ASSERT(0,"check_ota_partitoin_table_finish malloc erro\n");
    post_ota_read_flash(partition_table, FILECONFIG_SPIFLASH_START_ADDR, sizeof(partition_table_t));
    if(get_ota_partition_table_crc(partition_table) != partition_table->patitiontablechecksum) //校验分区表信息是否正确,(新增)
    {
        mprintf("[o] backup pt CRC error\r\n");
        vPortFree(partition_table);
        return;
    }
    mprintf("[o] pt restored from main\r\n");
    post_ota_erase_flash(FILECONFIG_SPIFLASH_BAK_ADDR, ERASE_4K);
    post_ota_write_flash(partition_table, FILECONFIG_SPIFLASH_BAK_ADDR, sizeof(partition_table_t));
    vPortFree(partition_table);
}

/**
 * 校验分区表中所有分区的CRC（user_code2 ~ user_file）
 * 用于判断分区数据是否完整
 */
static bool check_partition_crc(partition_table_t *partition_table)
{
    uint8_t *p = &partition_table->user_code2_version;
    for (int i = UPDATA_USER_CODE2; i < UPDATA_OVER_FLOW; i++)
    {
        //mprintf("check_partition_crc %x %x\r\n", get_partition_crc(((uint32_t *)p)[1], ((uint32_t *)p)[2]) , ((uint32_t *)p)[3]);
        if(get_partition_crc(((uint32_t *)p)[1], ((uint32_t *)p)[2]) != ((uint32_t *)p)[3])
        {
            mprintf("[o] partition %d CRC error\r\n", i);
            return false;
        }
        p += sizeof(single_partition_t);
    }
    return true;
}

/** 打印分区表关键偏移信息，用于调试定位 */
static void print_partition_table(partition_table_t *partition_table)
{
    mprintf("[o] pt: uc2=0x%x asr=0x%x dnn=0x%x vo=0x%x uf=0x%x\n",
        partition_table->user_code2_offset, partition_table->asr_cmd_model_offset,
        partition_table->dnn_model_offset, partition_table->voice_offset,
        partition_table->user_file_offset);
}

/**
 * 保存断点续传信息到NV
 * 保存pkt_data_size和partition_in_file，next_request_pkg在启动时从分区表计算
 */
void save_ota_resume_info(void)
{
#if (!OTA_SKIP_UNNEED_PACK)
    // 连续模式不支持断点续传（无法跳到断点包号），不保存
    return;
#endif
    ota_resume_info_t info;
    info.pkt_data_size = g_ota_status.pkt_data_size;
    info.partition_in_file = g_ota_status.partition_in_file;
    cinv_item_write(NVDATA_ID_OTA_RESUME_INFO, sizeof(info), &info);
    mprintf("[o] save bp: pkt=%d pf=0x%x\r\n", info.pkt_data_size, info.partition_in_file);
}

/**
 * 从NV加载断点续传信息
 * @param pkt_data_size 输出: 单包固件数据大小（0=无断点）
 * @param partition_in_file 输出: 固件分区在位图
 */
void load_ota_resume_info(ota_resume_info_t *info)
{
    if (cinv_item_read(NVDATA_ID_OTA_RESUME_INFO, sizeof(ota_resume_info_t), info, NULL) != CINV_OPER_SUCCESS)
    {
        info->pkt_data_size = 0;
        info->partition_in_file = 0;
        cinv_item_init(NVDATA_ID_OTA_RESUME_INFO, sizeof(ota_resume_info_t), info);
        mprintf("[o] no breakpoint\r\n");
        return;
    }
    mprintf("[o] load bp: pkt=%d pf=0x%x\r\n", info->pkt_data_size, info->partition_in_file);
}

/** 清除NV中的断点续传信息（OTA成功或失败时调用） */
void clear_ota_resume_info(void)
{
    ota_resume_info_t info = {0};
    cinv_item_write(NVDATA_ID_OTA_RESUME_INFO, sizeof(info), &info);
    mprintf("[o] bp cleared\r\n");
}

/** 保存分区备份地址到NV */
static void save_ota_wakeup_backup(uint32_t backup_addr)
{
    ota_wakeup_backup_t info;
    info.backup_addr = backup_addr;
    if (cinv_item_write(NVDATA_ID_OTA_WAKEUP_BACKUP, sizeof(info), &info) != CINV_OPER_SUCCESS)
    {
        cinv_item_init(NVDATA_ID_OTA_WAKEUP_BACKUP, sizeof(info), &info);
    }
}

/** 从NV读取分区备份地址，返回true表示有效 */
bool load_ota_wakeup_backup(ota_wakeup_backup_t *info)
{
    uint16_t real_len = 0;
    cinv_item_ret_t ret = cinv_item_read(NVDATA_ID_OTA_WAKEUP_BACKUP, sizeof(*info), info, &real_len);
    if (ret != CINV_OPER_SUCCESS)
    {
        memset(info, 0, sizeof(*info));
        return false;
    }
    return info->backup_addr != 0;
}

/** 清除NV中的分区备份地址 */
static void clear_ota_wakeup_backup(void)
{
    ota_wakeup_backup_t info = {0};
    cinv_item_write(NVDATA_ID_OTA_WAKEUP_BACKUP, sizeof(info), &info);
}

/**
 * 续传时从备份分区表初始化升级分区使能
 * 根据备份分区表中status字段判断: status!=0xF0且size>0的分区需要升级
 * 仅在断点续传时调用（正常流程由check_ota_new_partition_table初始化）
 */
uint8_t init_ota_partition_from_status(void)
{
    partition_table_t *partition_table_new = pvPortMalloc(sizeof(partition_table_t));
    if (!partition_table_new)
        CI_ASSERT(0,"init_ota_partition_from_status malloc erro\n");
    post_ota_read_flash(partition_table_new, FILECONFIG_SPIFLASH_BAK_ADDR, sizeof(partition_table_t));

    // 从分区索引1(user_code2)开始，跳过user_code1(不支持OTA)
    for (int i = 1; i < PARTITION_COUNT; i++)
    {
        uint8_t *enable = get_partition_enable(i);
        single_partition_t *part = get_partition_fields(partition_table_new, i);
        *enable = (part->status != 0xF0 && part->size > 0) ? 1 : 0;
        if (*enable)
            mprintf("[o] p%d upgrade (st=0x%x)\n", i, part->status);
    }

    vPortFree(partition_table_new);
    return OTA_SUCC;
}

/**
 * 续传时校验第一个待升级分区的CRC
 * 断电可能发生在分区数据已写完但status未更新时，此时CRC正确则标记为已完成
 * 只检查第一个enable分区，因为后续分区尚未开始写入，无需检查
 */
void check_ota_resume_partitions(void)
{
    partition_table_t *partition_table_new = pvPortMalloc(sizeof(partition_table_t));
    if (!partition_table_new)
        return;
    post_ota_read_flash(partition_table_new, FILECONFIG_SPIFLASH_BAK_ADDR, sizeof(partition_table_t));

    // 按分区顺序，只检查第一个enable的分区
    for (int i = 1; i < PARTITION_COUNT; i++)
    {
        uint8_t *enable = get_partition_enable(i);
        if (!*enable)
            continue;
        single_partition_t *part = get_partition_fields(partition_table_new, i);
        if (part->crc == get_partition_crc(part->addr, part->size))
        {
            mprintf("[o] p%d CRC ok, resume skip\r\n", i);
            part->status = 0xF0;
            *enable = 0;
            // status从0xFF改为0xF0，Flash可直接写（1→0），无需擦除
            post_ota_write_flash(partition_table_new, FILECONFIG_SPIFLASH_BAK_ADDR, sizeof(partition_table_t));
        }
        break;
    }

    vPortFree(partition_table_new);
}

/**
 * OTA结束后更新分区表
 * 校验备份分区表和所有分区CRC，通过则将备份分区表写入主分区表位置
 * 任何校验失败则尝试用主分区表恢复备份分区表
 * @param result OTA升级结果，非0表示升级失败
 * @return true更新成功, false更新失败
 */
uint8_t updata_partition_table(ota_err_t result)
{
    bool ret = true;
    partition_table_t *partition_table_new = pvPortMalloc(sizeof(partition_table_t));
    if (!partition_table_new)
        CI_ASSERT(0,"check_ota_partitoin_table_finish malloc erro\n");
    post_ota_read_flash(partition_table_new, FILECONFIG_SPIFLASH_BAK_ADDR, sizeof(partition_table_t));
    partition_table_t *partition_table = pvPortMalloc(sizeof(partition_table_t));
    if (!partition_table)
        CI_ASSERT(0,"check_ota_partitoin_table_finish malloc erro\n");
    post_ota_read_flash(partition_table, FILECONFIG_SPIFLASH_START_ADDR, sizeof(partition_table_t));

    if ((get_ota_partition_table_crc(partition_table_new) != partition_table_new->patitiontablechecksum) // 校验分区表信息是否正确
        || !check_partition_crc(partition_table_new) || result)                                      // 校验ota升级分区是否成功是否成功,升级发生错误
    {
        if(check_partition_crc(partition_table))
        {
            recover_partition_table_bak();
        }
        else
        {
            //这里更新状态 防止分区已写入错误值 但是状态仍标识正常
            partition_table_new->asr_cmd_model_status = 0xE0;
            partition_table_new->dnn_model_status = 0xE0;
            partition_table_new->voice_status = 0xE0;
            partition_table_new->user_file_status = 0xE0;
            post_ota_write_flash(partition_table_new, FILECONFIG_SPIFLASH_BAK_ADDR, sizeof(partition_table_t));
        }

        vPortFree(partition_table_new);
        vPortFree(partition_table);
        return false;
    }
    // 备份分区表与分区数据CRC全通过，升级确认成功，先清除旧备份信息
    if (OTA_BACKUP_EN)
        clear_ota_wakeup_backup();

    // 先写主分区表，确保设备可正常启动
    post_ota_erase_flash(FILECONFIG_SPIFLASH_START_ADDR, ERASE_4K);
    post_ota_write_flash(partition_table_new, FILECONFIG_SPIFLASH_START_ADDR, sizeof(partition_table_t));
    print_partition_table(partition_table_new);
    vPortFree(partition_table_new);
    vPortFree(partition_table);
    return ret;
}

/**
 * 初始化OTA分区状态（正常升级流程，非续传）
 * 设置第一个写入目标为备份分区表，擦除备份分区表区域
 */
void init_ota_partition_status()
{
    g_ota_status.ota_partition_table_enable = 1;
    g_ota_status.ota_user_code1_enable = 0;
    g_ota_status.ota_user_code2_enable = 0;
    g_ota_status.ota_asr_enable = 0;
    g_ota_status.ota_dnn_enable = 0;
    g_ota_status.ota_voice_enable = 0;
    g_ota_status.ota_user_file_enable = 0;
    g_ota_status.recv_size = 0;
    g_ota_status.pkt_data_size = 0;
    g_ota_status.next_request_pkg = 0;
    g_ota_status.pkt_skip_bytes = 0;
    g_ota_status.partition_in_file = 0;
    g_ota_status.offset = FILECONFIG_SPIFLASH_BAK_ADDR;
    g_ota_status.size = sizeof(partition_table_t);
    g_ota_status.pack_size = 0x1000; // 分区表在固件文件中的占位（连续模式：接收满占位才切换到下一分区）
    post_ota_erase_flash(g_ota_status.offset, ERASE_4K);
}

/**
 * 初始化唤醒词升级模式 (START param=2)
 * 清零全部升级状态（含断点、分区使能、写入进度），仅保留ota_reason
 * 唤醒词升级总是全新开始，不支持断点续传
 */
bool init_ota_combined_mode(void)
{
    ota_reason_t reason = g_ota_status.ota_reason;
    memset(&g_ota_status, 0, sizeof(g_ota_status));
    g_ota_status.ota_state = OTA_STA_WAKEUP;
    g_ota_status.ota_reason = reason;
    return true;
}

/**
 * 用唤醒词升级包首包的备份头更新备份分区表
 * 以主分区表为基础修改（进OTA前主表已校验有效，备表可能残留上次升级数据），
 * 头中列出的分区按新size/crc更新并标记status=0xFF待升级，其余分区保持原值
 * @param hdr 已通过magic/count校验的备份头
 * @return OTA_SUCC成功, OTA_ERR_BACKUP_FAIL备份信息缺失,
 *         OTA_ERR_PARTABLE_CRC主分区表损坏, OTA_ERR_HEAD_CRC分区id非法,
 *         OTA_ERR_FIRMWARE_SIZE分区size越界或升级后备份空间不足
 */
uint8_t update_backup_pt_from_header(backup_header_t *hdr)
{
    partition_table_t *pt = pvPortMalloc(sizeof(partition_table_t));
    if (!pt)
        return OTA_ERR_RES;
    post_ota_read_flash(pt, FILECONFIG_SPIFLASH_START_ADDR, sizeof(partition_table_t));
    if (get_ota_partition_table_crc(pt) != pt->patitiontablechecksum)
    {
        mprintf("[o] main pt CRC error\r\n");
        vPortFree(pt);
        return OTA_ERR_PARTABLE_CRC;
    }

    // 最后分区的写入边界：备份区起始（防止新数据覆盖备份区导致无法回滚），
    // 无备份模式用NV区起始
    uint32_t back_addr = pt->nv_data_offset;
    ota_wakeup_backup_t bk_info;
    if (OTA_BACKUP_EN)
    {
        if (!load_ota_wakeup_backup(&bk_info) || bk_info.backup_addr == 0)
        {
            vPortFree(pt);
            return OTA_ERR_BACKUP_FAIL;
        }
        back_addr = bk_info.backup_addr;
    }

    // 校验各分区id合法且新size不越界（下一分区addr或备份区起始为界）
    for (int i = 0; i < hdr->count; i++)
    {
        uint8_t id = hdr->entries[i].id;
        // code1(id=0)永不升级；id越界会导致分区表字段越界访问
        if (id < 1 || id >= PARTITION_COUNT)
        {
            mprintf("[o] combined id %d invalid\r\n", id);
            vPortFree(pt);
            return OTA_ERR_HEAD_CRC;
        }
        single_partition_t *part = get_partition_fields(pt, id);
        uint32_t max = (id < PARTITION_COUNT - 1)
                           ? get_partition_fields(pt, id + 1)->addr - part->addr
                           : back_addr - part->addr;
        if (hdr->entries[i].size > max)
        {
            mprintf("[o] p%d size 0x%x exceeds reserved 0x%x\r\n", id, hdr->entries[i].size, max);
            vPortFree(pt);
            return OTA_ERR_FIRMWARE_SIZE;
        }
    }

    // 先在内存中应用新size：备份空间预检查与后续crc/status标记统一使用
    for (int i = 0; i < hdr->count; i++)
        get_partition_fields(pt, hdr->entries[i].id)->size = hdr->entries[i].size;

    // 预检查升级后备份空间：分区变大可能导致开机重备份失败进而复位循环，升级前拦截
    if (OTA_BACKUP_EN)
    {
        static const uint8_t backup_en[] = {0, OTA_BACKUP_CODE2, OTA_BACKUP_ASR, OTA_BACKUP_DNN, OTA_BACKUP_VOICE, OTA_BACKUP_USERFILE};
        uint8_t bk_cnt = 0;
        uint32_t bk_data = 0;
        for (int i = 1; i < PARTITION_COUNT; i++)
        {
            if (!backup_en[i])
                continue;
            bk_cnt++;
            bk_data += OTA_ALIGN_4(get_partition_fields(pt, i)->size);
        }
        if (bk_cnt > 0)
        {
            uint32_t hdr_size = sizeof(backup_header_t) - (6 - bk_cnt) * sizeof(backup_entry_t);
            uint32_t needed = OTA_ALIGN_4K(hdr_size + bk_data);
            uint32_t uf_end = OTA_ALIGN_4K(pt->user_file_offset + pt->user_file_size);
            uint32_t avail = (uf_end <= pt->nv_data_offset) ? (pt->nv_data_offset - uf_end) : 0;
            if (needed > avail)
            {
                mprintf("[o] backup no space after update: need 0x%x avail 0x%x\r\n", needed, avail);
                vPortFree(pt);
                return OTA_ERR_FIRMWARE_SIZE;
            }
        }
    }

    // 应用新crc并标记待升级
    for (int i = 0; i < hdr->count; i++)
    {
        single_partition_t *part = get_partition_fields(pt, hdr->entries[i].id);
        part->crc = hdr->entries[i].crc;
        part->status = 0xFF;
    }
    pt->patitiontablechecksum = get_ota_partition_table_crc(pt);
    post_ota_erase_flash(FILECONFIG_SPIFLASH_BAK_ADDR, ERASE_4K);
    post_ota_write_flash((char *)pt, FILECONFIG_SPIFLASH_BAK_ADDR, sizeof(partition_table_t));
    vPortFree(pt);
    return OTA_SUCC;
}

/**
 * 备份指定分区到 NV 前的 flash 区域（自选分区备份）
 * 备份哪些分区由 user_config.h 中的 OTA_BACKUP_* 宏控制
 * pt 由调用方传入且已校验，不再自行读flash分区表（未校验的表可能带出越界size）
 * 格式: [3B "ota"][1B count][N*(1B id+4B size+2B crc+1B res)][各分区4B对齐数据]
 */
uint8_t backup_partitions(partition_table_t *pt)
{
    mprintf("[o] backup_partitions start\r\n");
    uint8_t ids[5], cnt = 0;
    uint32_t data_total = 0;
    static const uint8_t backup_en[] = {0, OTA_BACKUP_CODE2, OTA_BACKUP_ASR, OTA_BACKUP_DNN, OTA_BACKUP_VOICE, OTA_BACKUP_USERFILE};
    for (int i = 1; i < PARTITION_COUNT; i++)
    {
        if (!backup_en[i])
            continue;
        ids[cnt++] = i;
        data_total += OTA_ALIGN_4(get_partition_fields(pt, i)->size);
    }

    if (cnt == 0)
        return OTA_SUCC;

    clear_ota_wakeup_backup();
    uint32_t hdr_size = sizeof(backup_header_t) - (6 - cnt) * sizeof(backup_entry_t);
    uint32_t needed = OTA_ALIGN_4K(hdr_size + data_total);
    uint32_t backup_start = (pt->nv_data_offset - needed) & ~(ERASE_4K - 1);

    // 备份区必须在 user_file 之后、NV 之前
    uint32_t avail = pt->nv_data_offset - OTA_ALIGN_4K(pt->user_file_offset + pt->user_file_size);
    if (needed > avail || backup_start < pt->user_file_offset + pt->user_file_size)
    {
        mprintf("[o] backup no space: need 0x%x avail 0x%x\r\n", needed, avail);
        return OTA_ERR_BACKUP_FAIL;
    }

    uint8_t *buf = pvPortMalloc(OTA_CHECK_LENGTH);
    if (!buf)
    {
        mprintf("[o] backup malloc failed\r\n");
        return OTA_ERR_BACKUP_FAIL;
    }
    // 写入头
    memset(buf, 0, OTA_CHECK_LENGTH);
    backup_header_t *hdr = (backup_header_t *)buf;
    hdr->magic[0] = 'o';
    hdr->magic[1] = 't';
    hdr->magic[2] = 'a';
    hdr->count = cnt;
    for (int i = 0; i < cnt; i++)
    {
        single_partition_t *part = get_partition_fields(pt, ids[i]);
        hdr->entries[i].id = ids[i];
        hdr->entries[i].size = part->size;
        hdr->entries[i].crc = (uint16_t)part->crc;
    }

    /* 分块擦除并喂狗：备份区整块擦除实测超6s会触发看门狗复位循环 */
    for (uint32_t off = 0; off < needed;)
    {
        uint32_t n = needed - off > 0x40000 ? 0x40000 : needed - off;
        post_ota_erase_flash(backup_start + off, n);
        iwdg_feed(IWDG);
        off += n;
    }
    post_ota_write_flash((char *)buf, backup_start, hdr_size);
    // 顺序写入各分区数据
    uint32_t write_addr = backup_start + hdr_size;
    for (int i = 0; i < cnt; i++)
    {
        single_partition_t *part = get_partition_fields(pt, ids[i]);
        uint32_t left = part->size;
        uint32_t src = part->addr;
        iwdg_feed(IWDG);
        while (left > 0)
        {
            uint32_t n = left > OTA_CHECK_LENGTH ? OTA_CHECK_LENGTH : left;
            post_ota_read_flash((char *)buf, src, n);
            mprintf(".");
            post_ota_write_flash((char *)buf, write_addr, n);
            src += n;
            write_addr += n;
            left -= n;
        }
        write_addr += OTA_ALIGN_4(part->size) - part->size;
    }

    // 回读头部仅比对magic/count确认写入生效；长度与CRC期望值取自传入分区表，
    // 避免头部写入未生效（回读0xFF）时size为0xFFFFFFFF导致校验死循环
    backup_header_t vhdr;
    post_ota_read_flash((char *)&vhdr, backup_start, hdr_size);
    if (vhdr.magic[0] != 'o' || vhdr.magic[1] != 't' || vhdr.magic[2] != 'a' || vhdr.count != cnt)
    {
        mprintf("[o] backup header verify fail\r\n");
        vPortFree(buf);
        return OTA_ERR_BACKUP_FAIL;
    }
    uint32_t verify_addr = backup_start + hdr_size;
    for (int i = 0; i < cnt; i++)
    {
        uint32_t vs = vhdr.entries[i].size;
        uint16_t vc = vhdr.entries[i].crc;
        uint32_t left = vs;
        uint16_t crc = 0;
        iwdg_feed(IWDG); /* 分区级喂狗：单分区校验为纯读，远小于看门狗超时 */
        while (left > 0)
        {
            uint32_t n = left > OTA_CHECK_LENGTH ? OTA_CHECK_LENGTH : left;
            post_ota_read_flash((char *)buf, verify_addr, n);
            mprintf("-");
            crc = crc16_ccitt(crc, buf, n);
            verify_addr += n;
            left -= n;
        }
        if (crc != vc)
        {
            mprintf("[o] backup verify fail id=%d exp=0x%04x act=0x%04x\r\n", ids[i], vc, crc);
            vPortFree(buf);
            return OTA_ERR_BACKUP_FAIL;
        }
        verify_addr += OTA_ALIGN_4(vs) - vs;
    }
    save_ota_wakeup_backup(backup_start);
    mprintf("\r\n[o] backup %d parts at 0x%x ok\r\n", cnt, backup_start);
    vPortFree(buf);
    return OTA_SUCC;
}

/**
 * 从备份区恢复分区到主分区表位置（分区表损坏或分区校验失败时调用）
 * 逐分区校验CRC后恢复，跳过CRC不匹配的分区
 */
static void recover_from_backup(partition_table_t *main_partition)
{
    ota_wakeup_backup_t bk_info;
    if (!load_ota_wakeup_backup(&bk_info) || bk_info.backup_addr == 0)
        return;

    backup_header_t hdr;
    post_ota_read_flash((char *)&hdr, bk_info.backup_addr, sizeof(backup_header_t));
    if (hdr.magic[0] != 'o' || hdr.magic[1] != 't' || hdr.magic[2] != 'a' || hdr.count == 0 || hdr.count > 5)
        return;

    uint8_t *buf = pvPortMalloc(OTA_CHECK_LENGTH);
    if (!buf)
        return;
    mprintf("\r\n[o] recovery %d parts from 0x%x\r\n", hdr.count, bk_info.backup_addr);
    uint32_t hdr_size = sizeof(backup_header_t) - (6 - hdr.count) * sizeof(backup_entry_t);
    uint32_t bk_addr = bk_info.backup_addr + hdr_size;
    for (int i = 0; i < hdr.count && i < 5; i++)
    {
        uint8_t id = hdr.entries[i].id;
        uint32_t vs = hdr.entries[i].size;
        uint16_t vc = hdr.entries[i].crc;
        iwdg_feed(IWDG); /* 分区级喂狗：单分区各阶段操作均远小于看门狗超时 */

        uint16_t verify_crc = 0;
        uint32_t left = vs;
        uint32_t tmp = bk_addr;
        while (left > 0)
        {
            uint32_t n = left > OTA_CHECK_LENGTH ? OTA_CHECK_LENGTH : left;
            post_ota_read_flash((char *)buf, tmp, n);
            verify_crc = crc16_ccitt(verify_crc, buf, n);
            tmp += n;
            left -= n;
        }
        if (verify_crc != vc)
        {
            mprintf("[o] backup p%d CRC fail, skip\r\n", id);
            bk_addr += OTA_ALIGN_4(vs);
            continue;
        }

        uint32_t dst = get_partition_fields(main_partition, id)->addr;
        uint32_t erase_size = get_erase_partition_size(vs);
        /* 分块擦除并喂狗：大分区整块擦除耗时可能超过看门狗超时 */
        for (uint32_t off = 0; off < erase_size;)
        {
            uint32_t n = erase_size - off > 0x40000 ? 0x40000 : erase_size - off;
            post_ota_erase_flash(dst + off, n);
            iwdg_feed(IWDG);
            off += n;
        }
        for (uint32_t off = 0; off < vs; off += OTA_CHECK_LENGTH)
        {
            uint32_t n = vs - off > OTA_CHECK_LENGTH ? OTA_CHECK_LENGTH : vs - off;
            post_ota_read_flash((char *)buf, bk_addr + off, n);
            post_ota_write_flash((char *)buf, dst + off, n);
        }
        bk_addr += OTA_ALIGN_4(vs);
    }
    mprintf("\r\n[o] recovery %d parts ok\r\n", hdr.count);
    vPortFree(buf);
}

/**
 * 校验指定分区的备份是否有效（CRC校验）
 * @param partition_id 分区索引(1=code2, 2=asr, 3=dnn, 4=voice, 5=userfile)
 * @return true 备份有效或该分区未启用备份, false 备份损坏
 */
bool verify_backup_partition(uint8_t partition_id)
{
    static const uint8_t backup_en[] = {0, OTA_BACKUP_CODE2, OTA_BACKUP_ASR, OTA_BACKUP_DNN, OTA_BACKUP_VOICE, OTA_BACKUP_USERFILE};
    if (!backup_en[partition_id])
        return true;

    ota_wakeup_backup_t bk_info;
    if (!load_ota_wakeup_backup(&bk_info) || bk_info.backup_addr == 0)
    {
        mprintf("[o] backup addr not found for p%d\r\n", partition_id);
        return false;
    }

    backup_header_t hdr;
    post_ota_read_flash((char *)&hdr, bk_info.backup_addr, sizeof(backup_header_t));
    if (hdr.magic[0] != 'o' || hdr.magic[1] != 't' || hdr.magic[2] != 'a')
    {
        mprintf("[o] backup header invalid\r\n");
        return false;
    }

    int entry_idx = -1;
    for (int i = 0; i < hdr.count && i < 5; i++)
    {
        if (hdr.entries[i].id == partition_id)
        {
            entry_idx = i;
            break;
        }
    }
    if (entry_idx < 0)
    {
        mprintf("[o] backup entry not found for p%d\r\n", partition_id);
        return false;
    }

    uint32_t hdr_size = sizeof(backup_header_t) - (6 - hdr.count) * sizeof(backup_entry_t);
    uint32_t data_addr = bk_info.backup_addr + hdr_size;
    for (int i = 0; i < entry_idx; i++)
        data_addr += OTA_ALIGN_4(hdr.entries[i].size);

    uint32_t vs = hdr.entries[entry_idx].size;
    uint16_t vc = hdr.entries[entry_idx].crc;
    uint8_t *buf = pvPortMalloc(OTA_CHECK_LENGTH);
    if (!buf)
        return false;

    uint16_t crc = 0;
    uint32_t left = vs;
    while (left > 0)
    {
        uint32_t n = left > OTA_CHECK_LENGTH ? OTA_CHECK_LENGTH : left;
        post_ota_read_flash((char *)buf, data_addr, n);
        crc = crc16_ccitt(crc, buf, n);
        data_addr += n;
        left -= n;
    }
    vPortFree(buf);

    if (crc != vc)
    {
        mprintf("[o] backup p%d crc fail exp=0x%04x act=0x%04x\r\n", partition_id, vc, crc);
        return false;
    }
    return true;
}

/**
 * 进OTA模式时校验备份区内容，无效且分区数据源头完好时重新备份
 * OTA_HOST_REQ路径不经过开机数据校验，备份可能因运行期flash损坏而失效，
 * 需在升级开始前确保可回滚；数据源头也坏时不盲目备份，留给OTA重刷修复
 */
bool check_all_backup_valid(void)
{
    for (uint8_t id = 1; id <= 5; id++)
    {
        if (!verify_backup_partition(id))
        {
            mprintf("[o] backup p%d invalid, try re-backup\r\n", id);
            //清除备份标记
            clear_ota_wakeup_backup();
            return false;
        }
    }
    return true;
}

/**
 * 切换到下一个待升级分区
 * 按分区顺序查找第一个enable的分区:
 *   - 分区offset/size/crc一致且Flash数据CRC正确 → 跳过升级，标记status=0xF0
 *   - 否则 → 设置为当前写入目标，保存断点信息后擦除Flash
 * 所有分区均跳过或完成时，清除断点信息
 */
void set_ota_next_partition()
{
    partition_table_t *partition_table_new = pvPortMalloc(sizeof(partition_table_t));
    post_ota_read_flash(partition_table_new, FILECONFIG_SPIFLASH_BAK_ADDR, sizeof(partition_table_t));
    partition_table_t *partition_table_main = pvPortMalloc(sizeof(partition_table_t));
    post_ota_read_flash(partition_table_main, FILECONFIG_SPIFLASH_START_ADDR, sizeof(partition_table_t));
    g_ota_status.recv_size = 0;
    bool has_skip = false;

    for (int i = 1; i < PARTITION_COUNT; i++)
    {
        uint8_t *enable = get_partition_enable(i);
        if (!*enable)
            continue;

        single_partition_t *part_new = get_partition_fields(partition_table_new, i);
        #if (OTA_SKIP_UNNEED_PACK)
        single_partition_t *part_main = get_partition_fields(partition_table_main, i);
        // 分区addr/size/crc完全一致且Flash数据CRC正确，跳过升级
        if (part_new->addr == part_main->addr && part_new->size == part_main->size && part_new->crc == part_main->crc)
        {
            if (part_new->crc == get_partition_crc(part_new->addr, part_new->size))
            {
                mprintf("[o] p%d skip (off=0x%x s=0x%x crc=0x%x)\r\n",
                    i, part_new->addr, part_new->size, part_new->crc);
                part_new->status = 0xF0;
                *enable = 0;
                has_skip = true;
                continue;
            }
        }

        // 有skip分区时先写入备份分区表，再处理需要升级的分区
        if (has_skip)
            post_ota_write_flash(partition_table_new, FILECONFIG_SPIFLASH_BAK_ADDR, sizeof(partition_table_t));
        #endif

        memcpy(&g_ota_status.offset, &part_new->addr, 12);
        g_ota_status.size = part_new->size;
        g_ota_status.pack_size = get_firmware_partition_size(partition_table_new, i);
        // 唤醒词模式固件流按实际size连续下发，占位为4字节对齐（标准模式为4K占位），无需跳包
        if (g_ota_status.ota_state == OTA_STA_WAKEUP)
        {
            g_ota_status.pack_size = OTA_ALIGN_4(g_ota_status.size);
            g_ota_status.next_request_pkg = 0;
            g_ota_status.pkt_skip_bytes = 0;
        }
        #if (OTA_SKIP_UNNEED_PACK)
        // 累加固件文件中当前分区之前所有分区的实际大小，得到文件偏移
        // 分区大小=相邻分区offset差（与打包工具一致），partition_in_file筛掉未打包的分区
        if (g_ota_status.pkt_data_size > 0 )
        {
            uint32_t fw_off = 0x2000; // 文件头(4K) + 分区表(4K)
            for (int j = 1; j < i; j++)
            {
                if (g_ota_status.partition_in_file & (1 << j))
                fw_off += get_firmware_partition_size(partition_table_new, j);
            }
            g_ota_status.next_request_pkg = fw_off / g_ota_status.pkt_data_size;
            g_ota_status.pkt_skip_bytes = fw_off - g_ota_status.next_request_pkg * g_ota_status.pkt_data_size;
        }
        #endif
        mprintf("[o] offset=0x%x size=0x%x crc=0x%x\r\n",
        g_ota_status.offset, g_ota_status.size, g_ota_status.crc);
        post_ota_erase_flash(g_ota_status.offset, get_erase_partition_size(g_ota_status.size));
        vPortFree(partition_table_new);
        vPortFree(partition_table_main);
        return;
    }

    // 所有分区已完成，next_request_pkg=0xFFFF通知主端升级完成
    g_ota_status.next_request_pkg = 0xFFFF;
    post_ota_write_flash(partition_table_new, FILECONFIG_SPIFLASH_BAK_ADDR, sizeof(partition_table_t));
    g_ota_status.offset = 0;
    g_ota_status.size = 0;
    g_ota_status.pack_size = 0;
    clear_ota_resume_info();
    vPortFree(partition_table_new);
    vPortFree(partition_table_main);
}


/**
 * 校验新写入的备份分区表
 * 1. 校验分区表CRC
 * 2. 初始化升级分区使能（status!=0xF0且size>0的分区）
 * 3. 校验硬件版本、产品ID、芯片类型、Flash布局、分区版本
 * 4. 不升级的分区用主分区表内容覆盖（保持一致性）
 * 5. 若有分区数据被覆盖，重新计算校验和并写回备份分区表
 */
uint8_t check_ota_new_partition_table()
{
    uint8_t ret = OTA_SUCC;
    partition_table_t *partition_table_new = pvPortMalloc(sizeof(partition_table_t));
    post_ota_read_flash((char *)partition_table_new, FILECONFIG_SPIFLASH_BAK_ADDR, sizeof(partition_table_t));
    print_partition_table(partition_table_new);
    if (get_ota_partition_table_crc(partition_table_new) != partition_table_new->patitiontablechecksum)
    {
        mprintf("[o] pt CRC error\r\n");
        ret = OTA_ERR_PARTABLE_CRC;
        goto err_clean1;
    }

    // 分区表校验通过，初始化升级分区使能信息和固件文件分区位图（跳过code1索引0）
    g_ota_status.partition_in_file = 0;
    for (int i = 1; i < PARTITION_COUNT; i++)
    {
        uint8_t *enable = get_partition_enable(i);
        single_partition_t *part = get_partition_fields(partition_table_new, i);
        *enable = (part->status != 0xF0 && part->size > 0) ? 1 : 0;
        // status=0xFF的分区数据在固件文件中，用于跳包时计算文件偏移
        if (part->status != 0xF0 && part->size > 0)
            g_ota_status.partition_in_file |= (1 << i);
        if (*enable)
            mprintf("[o] p%d upgrade (st=0x%x)\n", i, part->status);
    }

    partition_table_t *partition_table = pvPortMalloc(sizeof(partition_table_t));
    post_ota_read_flash((char *)partition_table, FILECONFIG_SPIFLASH_START_ADDR, sizeof(partition_table_t));
    if (partition_table_new->user_code2_offset != partition_table->user_code2_offset)
    {
        mprintf("[o] code off mismatch\r\n");
        ret = OTA_ERR_OTA_CODE_SIZE;
        goto err_clean2;
    }
    if (g_ota_status.enable_check_hard_ver
        && partition_table->hard_ware_version != partition_table_new->hard_ware_version)
    {
        mprintf("[o] hardware version mismatch\r\n");
        ret = OTA_ERR_HARDWARE;
        goto err_clean2;
    }
    if (g_ota_status.enable_check_pid
        && memcmp(partition_table->product_id, partition_table_new->product_id, sizeof(partition_table->product_id)) != 0)
    {
        mprintf("[o] product ID mismatch\r\n");
        ret = OTA_ERR_PID;
        goto err_clean2;
    }
    if (g_ota_status.enable_check_chip_type
        && memcmp(partition_table->ChipName, partition_table_new->ChipName, sizeof(partition_table->ChipName)) != 0)
    {
        mprintf("[o] chip type mismatch\r\n");
        ret = OTA_ERR_CHIP_TYPE;
        goto err_clean2;
    }
    if (g_ota_status.enable_check_flash_size
        && partition_table->nv_data_offset != partition_table_new->nv_data_offset)
    {
        mprintf("[o] flash layout mismatch\r\n");
        ret = OTA_ERR_FLASH_SIZE;
        goto err_clean2;
    }
    if (g_ota_status.enable_check_part_ver)
    {
        for (int i = 1; i < PARTITION_COUNT; i++)
        {
            uint8_t *enable = get_partition_enable(i);
            if (*enable && get_partition_fields(partition_table, i)->version
                == get_partition_fields(partition_table_new, i)->version)
            {
                mprintf("[o] partition %d version unchanged\r\n", i);
                ret = OTA_ERR_PARTITION_VER;
                goto err_clean2;
            }
        }
    }

    // 备份启用时校验新分区表备份空间是否充足
    if (OTA_BACKUP_EN)
    {
        // 已有备份区不能与新userfile重叠
        ota_wakeup_backup_t bk_info;
        if (load_ota_wakeup_backup(&bk_info) && bk_info.backup_addr != 0)
        {
            uint32_t end = partition_table_new->user_file_offset + partition_table_new->user_file_size;
            if (end > bk_info.backup_addr)
            {
                mprintf("[o] userfile end 0x%x exceeds backup 0x%x\r\n", end, bk_info.backup_addr);
                ret = OTA_ERR_FIRMWARE_SIZE;
                goto err_clean2;
            }
        }
        // 计算新分区表下备份所需空间
        static const uint8_t backup_en[] = {0, OTA_BACKUP_CODE2, OTA_BACKUP_ASR, OTA_BACKUP_DNN, OTA_BACKUP_VOICE, OTA_BACKUP_USERFILE};
        uint8_t bk_cnt = 0;
        uint32_t bk_data = 0;
        for (int i = 1; i < PARTITION_COUNT; i++)
        {
            if (!backup_en[i])
                continue;
            bk_cnt++;
            bk_data += OTA_ALIGN_4(get_partition_fields(partition_table_new, i)->size);
        }
        if (bk_cnt > 0)
        {
            uint32_t hdr_size = sizeof(backup_header_t) - (6 - bk_cnt) * sizeof(backup_entry_t);
            uint32_t needed = OTA_ALIGN_4K(hdr_size + bk_data);
            uint32_t uf_end = OTA_ALIGN_4K(partition_table_new->user_file_offset + partition_table_new->user_file_size);
            uint32_t avail = (uf_end <= partition_table_new->nv_data_offset) ? (partition_table_new->nv_data_offset - uf_end) : 0;
            if (needed > avail)
            {
                mprintf("[o] backup no space: need 0x%x avail 0x%x\r\n", needed, avail);
                ret = OTA_ERR_FIRMWARE_SIZE;
                goto err_clean2;
            }
        }
    }
    // code1永不升级，若新分区表code1字段与旧的不同，用旧数据覆盖并更新备份
    single_partition_t *code1_new = get_partition_fields(partition_table_new, 0);
    single_partition_t *code1_old = get_partition_fields(partition_table, 0);
    if (memcmp(code1_new, code1_old, sizeof(single_partition_t)) != 0)
    {
        memcpy(code1_new, code1_old, sizeof(single_partition_t));
        partition_table_new->patitiontablechecksum = get_ota_partition_table_crc(partition_table_new);
        post_ota_erase_flash(FILECONFIG_SPIFLASH_BAK_ADDR, ERASE_4K);
        post_ota_write_flash((char *)partition_table_new, FILECONFIG_SPIFLASH_BAK_ADDR, sizeof(partition_table_t));
    }
    // 分区表校验通过，记录断点信息
    save_ota_resume_info();

err_clean2:
    vPortFree(partition_table);
err_clean1:
    vPortFree(partition_table_new);
    return ret;
}

/**
 * 写入数据到当前分区
 * 处理跨分区场景：一包数据可能跨越分区边界，先写满当前分区再递归写入剩余数据
 * 分区写满后：校验CRC → 更新备份分区表status → 保存断点信息 → 切换下一分区
 * @param buffer 数据指针
 * @param size 数据长度
 * @return OTA_SUCC成功, 其他错误码
 */
uint8_t check_ota_new_firmware(); // 前向声明

uint8_t write_ota_data(const uint8_t *buffer, const uint32_t size)
{
    uint8_t status = OTA_SUCC;
    // 所有分区已完成时size=0，直接丢弃数据
    if (g_ota_status.size == 0)
        return OTA_SUCC;
#if (OTA_SKIP_UNNEED_PACK)
    uint32_t remaining = g_ota_status.size - g_ota_status.recv_size;
    uint32_t write_len = (size < remaining) ? size : remaining;
    post_ota_write_flash(buffer, g_ota_status.offset + g_ota_status.recv_size, write_len);
    mprintf("write %d bytes to partition offset 0x%08x, recv size %d\r\n", write_len, g_ota_status.offset + g_ota_status.recv_size, g_ota_status.recv_size);
    g_ota_status.recv_size += write_len;
    if (g_ota_status.recv_size < g_ota_status.size)
        return OTA_SUCC;
#else
    // 连续模式：recv_size按接收量累计（推进到分区占位边界触发切换），
    // 写入量受实际size截断（分区padding不写Flash）
    uint32_t write_off = g_ota_status.recv_size;
    g_ota_status.recv_size += size;
    uint32_t write_len = size; // 函数级作用域：递归跨分区时用于定位剩余数据
    if (write_off < g_ota_status.size)
    {
        if (write_off + write_len > g_ota_status.size)
            write_len = g_ota_status.size - write_off;
        post_ota_write_flash(buffer, g_ota_status.offset + write_off, write_len);
        mprintf("write %d bytes to partition offset 0x%08x, recv size %d\r\n", write_len, g_ota_status.offset + write_off, write_off);
    }
    if (g_ota_status.recv_size < g_ota_status.pack_size)
        return OTA_SUCC;
#endif
    // 分区写满，校验当前分区
    if (g_ota_status.ota_partition_table_enable)
    {
        status = check_ota_new_partition_table();
        if (status == OTA_SUCC)
        {
            g_ota_status.ota_partition_table_enable = 0;
        }
    }
    else
    {
        status = check_ota_new_firmware();
    }

    if (status == OTA_SUCC)
    {
        // 唤醒词模式分区数据仅4字节对齐且顺序下发，同包可能跨分区：
        // [当前分区尾数据][对齐padding][下一分区数据]，跳过padding后递归写入
        // （size为4的倍数时pad为0，剩余数据仍是下一分区开头，同样需递归）
        // 标准模式4K对齐由跳包机制对齐包边界，同包剩余为纯padding，丢弃
        uint32_t pad = (g_ota_status.ota_state == OTA_STA_WAKEUP)
                           ? OTA_ALIGN_4(g_ota_status.size) - g_ota_status.size : 0;
        set_ota_next_partition();
        if (g_ota_status.ota_state == OTA_STA_WAKEUP && write_len < size && g_ota_status.size > 0)
        {
            uint32_t left = size - write_len;
            status = write_ota_data(buffer + write_len + (left > pad ? pad : 0),
                                    left > pad ? left - pad : 0);
        }
    }
    return status;
}

/**
 * 校验当前分区固件CRC
 * 校验通过后将备份分区表中对应分区的status从0xFF改为0xF0（Flash可直接1→0写入）
 * 同时清除该分区的enable标志
 */
uint8_t check_ota_new_firmware()
{
    uint32_t crc;
    crc = get_partition_crc(g_ota_status.offset, g_ota_status.size);
    if(crc != g_ota_status.crc || crc == 0)
    {
        mprintf("[o] CRC err exp=0x%04x got=0x%04x\r\n", g_ota_status.crc, crc);
        return OTA_ERR_PART_CRC;
    }
    mprintf("[o] CRC ok\r\n");

    // 校验通过，设置对应分区状态并更新备份分区表
    partition_table_t *partition_table_new = pvPortMalloc(sizeof(partition_table_t));
    if (!partition_table_new)
        return OTA_ERR_RES;
    post_ota_read_flash(partition_table_new, FILECONFIG_SPIFLASH_BAK_ADDR, sizeof(partition_table_t));

    for (int i = 0; i < PARTITION_COUNT; i++)
    {
        uint8_t *enable = get_partition_enable(i);
        if (*enable)
        {
            get_partition_fields(partition_table_new, i)->status = 0xF0;
            *enable = 0;
            break;
        }
    }

    // status从0xFF改为0xF0，Flash可直接写（1→0），无需擦除
    post_ota_write_flash(partition_table_new, FILECONFIG_SPIFLASH_BAK_ADDR, sizeof(partition_table_t));
    vPortFree(partition_table_new);
    return OTA_SUCC;
}



/**
 * 开机时检查OTA状态，决定是否进入OTA模式
 * 判断优先级:
 *   1. NV中标记为主端请求OTA → 直接进入OTA模式
 *   2. 主备分区表一致 → OTA已完成，无需升级
 *   3. 主分区表有效且分区CRC正确 → OTA已完成，同步备份分区表
 *   4. 备份分区表有效且分区CRC正确 → OTA已完成，补设status并同步
 *   5. 主备分区表均无效 → 需要OTA升级才能正常运行
 * @return OTA_FINISH=已完成, OTA_HOST_REQ=主端请求, OTA_CRC_ERR=需要升级
 */
uint8_t check_ota_finish()
{
    uint8_t ota_flag = OTA_TEST;
    // 读取主分区表
    partition_table_t *main_partition = pvPortMalloc(sizeof(partition_table_t));
    if (!main_partition)
    {
        mprintf("[o] main_partition malloc failed\r\n");
        vTaskDelay(pdMS_TO_TICKS(50));
        dpmu_software_reset_system_config();
    }
    memset(main_partition, 0, sizeof(partition_table_t));
    post_ota_read_flash(main_partition, FILECONFIG_SPIFLASH_START_ADDR, sizeof(partition_table_t));
    // 读取备份分区表
    partition_table_t *backup_partition = pvPortMalloc(sizeof(partition_table_t));
    if (!backup_partition)
    {
        mprintf("[o] main_partition malloc failed\r\n");
        vTaskDelay(pdMS_TO_TICKS(50));
        dpmu_software_reset_system_config();
    }
    memset(backup_partition, 0, sizeof(partition_table_t));
    post_ota_read_flash(backup_partition, FILECONFIG_SPIFLASH_BAK_ADDR, sizeof(partition_table_t));

    //主分区可能无效，需要使用crc校验
    if(get_ota_partition_table_crc(main_partition) != main_partition->patitiontablechecksum)
    {
        mprintf("[o] main partition table invalid\r\n");
        // 记录备份分区表的保护区域边界（boot+code1），OTA擦除/写入时做越界校验
        g_flash_protect_end = backup_partition->user_code2_offset;
        print_partition_table(backup_partition);
        cinv_init(backup_partition->nv_data_offset, backup_partition->nv_data_size);
        goto upgrade;
    }
    cinv_init(main_partition->nv_data_offset, main_partition->nv_data_size);
    // 主分区表有效，记录保护区域边界用于OTA越界校验
    g_flash_protect_end = main_partition->user_code2_offset;
    print_partition_table(main_partition);
    mprintf("[o] ver: s=%d.%d.%d h=%d.%d.%d\r\n", 
        (main_partition->soft_ware_version >> 16) & 0xff, (main_partition->soft_ware_version >> 8) & 0xff, main_partition->soft_ware_version & 0xff, 
        (main_partition->hard_ware_version >> 16) & 0xff, (main_partition->hard_ware_version >> 8) & 0xff, main_partition->hard_ware_version & 0xff);
    
    init_ota_mcu_status(&ota_flag);
    if(ota_flag == OTA_STA_ENTER)
    {
        mprintf("[o] OTA mode: host request\r\n");
        vPortFree(main_partition);
        return OTA_HOST_REQ;
    }
    // 比较主分区表和备份分区表
    if(memcmp(main_partition, backup_partition, sizeof(partition_table_t)) == 0)
    {
        // 分区严格检查，确保所有字段都一致
        iwdg_feed(IWDG); /* 全分区CRC校验耗时数秒，前置喂狗 */
        if(!check_partition_crc(main_partition))
        {
            mprintf("[o] main partition table strict check failed\r\n");
            // 非升级阶段发现数据破坏：从备份区恢复后复检，仍失败才进入OTA模式
            if (OTA_BACKUP_EN)
            {
                goto BACK_RECOVER;
            }
            else
            {
                vPortFree(main_partition);
                vPortFree(backup_partition);
                return OTA_CRC_ERR;
            }
        }
        //更新主表code2状态为0xF0
        if(main_partition->user_code2_status == 0xFF)
        {
            main_partition->user_code2_status = 0xF0;
            post_ota_erase_flash(FILECONFIG_SPIFLASH_START_ADDR, ERASE_4K);
            post_ota_write_flash(main_partition, FILECONFIG_SPIFLASH_START_ADDR, sizeof(partition_table_t));
        }
        //更新备表code2状态为0xF0
        if(backup_partition->user_code2_status == 0xFF)
        {
            backup_partition->user_code2_status = 0xF0;
            post_ota_erase_flash(FILECONFIG_SPIFLASH_BAK_ADDR, ERASE_4K);
            post_ota_write_flash(backup_partition, FILECONFIG_SPIFLASH_BAK_ADDR, sizeof(partition_table_t));
        }
        // 固件有效，按配置备份变化的分区
        if (OTA_BACKUP_EN)
        {
            ota_wakeup_backup_t bk_info;
            bool need_backup = true;
            if (load_ota_wakeup_backup(&bk_info) && bk_info.backup_addr != 0)
            {
                uint8_t *bk_buf = pvPortMalloc(sizeof(backup_header_t));
                if (bk_buf)
                {
                    post_ota_read_flash((char *)bk_buf, bk_info.backup_addr, sizeof(backup_header_t));
                    backup_header_t *hdr = (backup_header_t *)bk_buf;
                    if (hdr->magic[0] == 'o' && hdr->magic[1] == 't' && hdr->magic[2] == 'a')
                    {
                        need_backup = false;
                        for (int i = 0; i < hdr->count && i < 5; i++)
                        {
                            single_partition_t *part = get_partition_fields(main_partition, hdr->entries[i].id);
                            if (part->size != hdr->entries[i].size || (uint16_t)part->crc != hdr->entries[i].crc)
                            {
                                need_backup = true;
                                break;
                            }
                        }
                    }
                    vPortFree(bk_buf);
                }
            }
            if (need_backup)
            {
                iwdg_feed(IWDG); /* 备份全程超10s，前置喂狗，函数内部循环持续喂 */
                if(OTA_ERR_BACKUP_FAIL == backup_partitions(main_partition))
                {
                    vTaskDelay(pdMS_TO_TICKS(20));
                    dpmu_software_reset_system_config();
                }
            }
            else
                mprintf("[o] backup skip, no change\r\n");
        }

        mprintf("[o] partition tables consistent, no upgrade needed\r\n");
        vPortFree(main_partition);
        vPortFree(backup_partition);
        return OTA_FINISH;
    }

BACK_RECOVER:
    // 主备不一致，尝试从备份恢复分区
    iwdg_feed(IWDG); /* 恢复含大量擦写，前置喂狗，函数内部循环持续喂 */
    recover_from_backup(main_partition);

    // 情况1: 使用主分区表校验整个分区
    iwdg_feed(IWDG); /* 恢复刚完成，重新喂狗再跑全分区CRC校验 */
    if(get_ota_partition_table_crc(main_partition) == main_partition->patitiontablechecksum && check_partition_crc(main_partition))
    {
        mprintf("[o] OTA completed via main partition table\r\n");
        // 使用主分区表覆盖备份分区表
        post_ota_erase_flash(FILECONFIG_SPIFLASH_BAK_ADDR, ERASE_4K);
        post_ota_write_flash(main_partition, FILECONFIG_SPIFLASH_BAK_ADDR, sizeof(partition_table_t));
        clear_ota_resume_info();
        vPortFree(main_partition);
        vPortFree(backup_partition);
        return OTA_FINISH;
    }

upgrade:
    // 情况2: 使用备份分区表校验整个分区
    iwdg_feed(IWDG); /* 上一校验已耗时数秒，重新喂狗再跑备份表全分区CRC */
    if(get_ota_partition_table_crc(backup_partition) == backup_partition->patitiontablechecksum && check_partition_crc(backup_partition))
    {
        mprintf("[o] OTA completed via backup partition table\r\n");
        // 自愈路径：备份分区表+分区数据CRC全通过，先清除旧备份指针
        if (OTA_BACKUP_EN)
            clear_ota_wakeup_backup();
        // 分区数据完整但status可能未更新，补设所有status为0xF0
        for (int i = 0; i < PARTITION_COUNT; i++)
        {
            get_partition_fields(backup_partition, i)->status = 0xF0;
        }
        clear_ota_resume_info();
        // 先写主分区表，确保设备可正常启动
        post_ota_erase_flash(FILECONFIG_SPIFLASH_START_ADDR, ERASE_4K);
        post_ota_write_flash(backup_partition, FILECONFIG_SPIFLASH_START_ADDR, sizeof(partition_table_t));
        // 再同步备份分区表
        post_ota_write_flash(backup_partition, FILECONFIG_SPIFLASH_BAK_ADDR, sizeof(partition_table_t));
        write_ota_mcu_status(OTA_STA_SUC);
        vPortFree(main_partition);
        vPortFree(backup_partition);
        return OTA_FINISH;
    }
    // 其他情况认为失败，进入OTA模式
    mprintf("[o] both partition tables corrupt, enter OTA mode\r\n");
    vPortFree(main_partition);
    vPortFree(backup_partition);
    return OTA_CRC_ERR;
}
