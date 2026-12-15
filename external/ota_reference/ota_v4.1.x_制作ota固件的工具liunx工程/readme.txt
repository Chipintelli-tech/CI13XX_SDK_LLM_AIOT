先make clean,
再make
将固件放到同一目录，运行：./spilt_firmware Firmware_V2.0.0.bin

生成ota_firmware.bin文件，用于主端升级

ota_partition_enable[5] 数组对应需要使能哪些ota分区，为1就打包到ota固件，0为不打包到ota固件