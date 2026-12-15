/**
 * @file cias_config.h
 * @brief OTA固件打包工具配置，定义分区表结构和公共接口
 *
 * 分区表结构必须与设备端ota_config.h中的定义保持一致，
 * 使用#pragma pack(1)避免编译器对齐填充导致字段偏移错误。
 */
#ifndef __CIAS_OTA_CONFIG_H__
#define __CIAS_OTA_CONFIG_H__
#include <stdint.h>
#include <stdbool.h>
#define DEBUG_LOG 1
#define OUT_DEBUG_INFO 1

#define HEAD_LENGTH                        0x6000  // 原始固件中分区表起始偏移，前0x6000为boot等无效数据
#define PACK_LENGTH_4K                     4096

#pragma pack(1)
typedef struct
{
    uint32_t manu_facturer_id;    //32Bit
    uint32_t product_id[2];      //64Bit (MAC Address)
//
    uint32_t hard_ware_name[16];        //String
    uint32_t hard_ware_version;         //Vm.n.x.y
    uint32_t soft_ware_name[16];        //String,Exporting to Packet file name
    uint32_t soft_ware_version;         //Vm.n.x.y
//
    uint32_t bootloader_version; //Vm.n.x.y
    char ChipName[9];
    uint8_t FirmwareFormatVer;
    uint8_t reserve[4];
//
    uint32_t user_code1_version;
    uint32_t user_code1_offset;
    uint32_t user_code1_size;
    uint32_t user_code1_crc;
    uint8_t user_code1_status;
//
    uint32_t user_code2_version;
    uint32_t user_code2_offset;
    uint32_t user_code2_size;
    uint32_t user_code2_crc;
    uint8_t user_code2_status;
//
    uint32_t asr_cmd_model_version;
    uint32_t asr_cmd_model_offset;
    uint32_t asr_cmd_model_size;
    uint32_t asr_cmd_model_crc;
    uint8_t asr_cmd_model_status;
//
    uint32_t dnn_model_version;
    uint32_t dnn_model_offset;
    uint32_t dnn_model_size;
    uint32_t dnn_model_crc;
    uint8_t dnn_model_status;
//
    uint32_t voice_version;
    uint32_t voice_offset;
    uint32_t voice_size;
    uint32_t voice_crc;
    uint8_t voice_status;
//
    uint32_t user_file_version;
    uint32_t user_file_offset;
    uint32_t user_file_size;
    uint32_t user_file_crc;
    uint8_t user_file_status;
//
    uint32_t nv_data_offset;
    uint32_t nv_data_size;

    uint16_t patitiontablechecksum;
}partition_table_t;
#pragma pack()

/**
 * @brief 计算按4K对齐的擦除区域大小
 */
uint32_t get_erase_area(uint32_t size);

/**
 * @brief 打印分区表信息
 */
void print_partition_table(partition_table_t *partition_table);

/**
 * @brief 计算分区表校验和（累加和，不含status字段）
 *
 * 计算时将所有status字段置为固定值后再累加，
 * 因为status在设备端写入Flash后才确定，不应参与校验。
 */
uint16_t get_partition_table_crc(partition_table_t *partition_table);

/**
 * @brief 从原始固件中提取指定分区数据写入OTA固件
 */
bool spilt_firmware(char* output_file_name, FILE* file_input, partition_table_t *partition_table, uint32_t offset, uint32_t size);
#endif


