/**
 * @file main.c
 * @brief OTA固件打包工具主程序
 *
 * 将原始固件按分区拆分，生成OTA升级固件。输出文件结构：
 *   [0x0000, 0x0FFF] 固件头：包含待升级分区名称列表及CRC
 *   [0x1000, 0x1FFF] 分区表：完整分区表信息，status标记升级状态
 *   [0x2000, ...]    固件数据：各升级分区的二进制数据顺序拼接
 *
 * 用法：./spilt_firmware <原始固件路径>
 */
#include <sys/types.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <semaphore.h>
#include <stdint.h>
#include <stdbool.h>
#include <time.h>
#include <sys/types.h>
#include <sys/ipc.h>
#include <sys/msg.h>
#include "cias_config.h"
#include "cias_crc.h"

FILE* file_input;
FILE* file_output;

// 分区名称，与设备端ota_config.h中的分区索引对应（跳过code1）
char ota_partation_name[5][12] = {
    "user_code2",
    "asr",
	"dnn",
    "voice",
    "user_file"
};

// 各分区是否包含在OTA固件中，1=包含，0=跳过
char ota_partition_enable[5] = {1,1,1,1,1};

int main(int argc, char *argv[])
{
    char *file_name = argv[1];
	char *firmware = NULL;
	int read_len;
	uint32_t firmware_size;
    file_input = fopen(file_name, "r");
	if (!file_input)
	{
		printf("固件打开失败!!!\r\n");
		return 1;
	}

	// 从原始固件0x6000偏移处读取分区表
	partition_table_t *partition_table = malloc(sizeof(partition_table_t));
	fseek(file_input, HEAD_LENGTH, SEEK_SET);
	read_len = fread(partition_table, sizeof(uint8_t), sizeof(partition_table_t), file_input);
	if (read_len != sizeof(partition_table_t))
	{
		free(partition_table);
		fclose(file_input);
		return 1;
	}
	print_partition_table(partition_table);

	// 重新计算校验和，确保与设备端计算方式一致
	partition_table->patitiontablechecksum = get_partition_table_crc(partition_table);

	// 设置分区升级状态：0xFF=待升级，0xF0=跳过
	partition_table->user_code1_status = 0xF0;  // code1永不升级
	partition_table->user_code2_status = ota_partition_enable[0] ? 0xFF : 0xF0;
	partition_table->asr_cmd_model_status = ota_partition_enable[1] ? 0xFF : 0xF0;
	partition_table->dnn_model_status = ota_partition_enable[2] ? 0xFF : 0xF0;
	partition_table->voice_status = ota_partition_enable[3] ? 0xFF : 0xF0;
	partition_table->user_file_status = ota_partition_enable[4] ? 0xFF : 0xF0;

	char output[100] = {0};
    sprintf(output, "ota_firmware.bin");
    remove(output);
	FILE* file_output = fopen(output, "w+");
    if (!file_output) {
        printf("%s 文件创建失败\n", output);
        free(partition_table);
        fclose(file_input);
        return 1;
    }

	// 构造固件头：包含待升级分区名称列表
	char *head = malloc(4096);
    head[3] = 0;  // 分区计数
	uint32_t head_len = 2;
	uint32_t ota_output_offset = 0;
	for (size_t i = 0; i < 5; i++)
	{
		if (ota_partition_enable[i] == 1)
		{
			head[3] ++;
			memcpy(&head[head_len+2],ota_partation_name[i], strlen(ota_partation_name[i]));
			head_len += strlen(ota_partation_name[i]);
		}

	}
	// 固件头格式：[长度高字节][长度低字节][分区名数据...][CRC高字节][CRC低字节]
	uint16_t head_crc = crc16_ccitt(0, &head[2], head_len);
	head[0] = head_len >> 8;
	head[1] = head_len;
	head[head_len + 2] = head_crc >> 8;
	head[head_len + 3] = head_crc;

	// 写入固件头，占满4K对齐
	fseek(file_output, ota_output_offset, SEEK_SET);
	fwrite(head, sizeof(uint8_t), head_len + 4, file_output);
	ota_output_offset += PACK_LENGTH_4K;

	// 写入分区表，4K对齐
	fseek(file_output, ota_output_offset, SEEK_SET);
    memset(head, 0xff, PACK_LENGTH_4K);
    memcpy(head, partition_table, sizeof(partition_table_t));
    fwrite(head, sizeof(uint8_t), PACK_LENGTH_4K, file_output);
	ota_output_offset += PACK_LENGTH_4K;

	// 逐分区读取原始固件数据并写入OTA固件
	uint32_t partition_firmware_size = 0;
	for (size_t i = 0; i < 5; i++)
	{
		if (ota_partition_enable[i] == 1)
		{
			fseek(file_output, ota_output_offset, SEEK_SET);
			// 分区大小通过相邻分区offset差值计算，user_file通过size字段获取
			if (i == 0)
			{
				fseek(file_input, partition_table->user_code2_offset, SEEK_SET);
				firmware_size = partition_table->asr_cmd_model_offset - partition_table->user_code2_offset;
			}
			else if (i == 1)
			{
				fseek(file_input, partition_table->asr_cmd_model_offset, SEEK_SET);
				firmware_size = partition_table->dnn_model_offset - partition_table->asr_cmd_model_offset;
			}
			else if (i == 2)
			{
				fseek(file_input, partition_table->dnn_model_offset, SEEK_SET);
				firmware_size = partition_table->voice_offset - partition_table->dnn_model_offset;
			}
			else if (i == 3)
			{
				fseek(file_input, partition_table->voice_offset, SEEK_SET);
				firmware_size = partition_table->user_file_offset - partition_table->voice_offset;
			}
			else if (i == 4)
			{
				fseek(file_input, partition_table->user_file_offset, SEEK_SET);
				firmware_size = partition_table->user_file_size;
			}
			firmware = malloc(firmware_size);
			int len = fread(firmware, sizeof(uint8_t), firmware_size, file_input);
			if (len != firmware_size) {
				printf("%s 文件读取失败\n", ota_partation_name[i]);
				free(firmware);
				free(head);
				free(partition_table);
				fclose(file_output);
				fclose(file_input);
				return 1;
			}
			len = fwrite(firmware, sizeof(uint8_t), firmware_size, file_output);
			if (len != firmware_size) {
				printf("%s 文件写入失败\n", ota_partation_name[i]);
				free(firmware);
				free(head);
				free(partition_table);
				fclose(file_output);
				fclose(file_input);
				return 1;
			}
			ota_output_offset += firmware_size;
			free(firmware);
		}
	}

	free(head);
	free(partition_table);
	fclose(file_output);
	fclose(file_input);
	return 0;
}

