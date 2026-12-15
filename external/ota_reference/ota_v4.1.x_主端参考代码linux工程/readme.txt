编译
make clean
make 

运行：
./cias_ota_master /dev/ttyUSB0 ota_firmware.bin


提醒：
user用户运行程序之前，需要修改串口操作权限：sudo chmod 777 /dev/ttyUSB0