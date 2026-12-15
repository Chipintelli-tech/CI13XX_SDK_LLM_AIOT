# OTA 升级固件子工程
#
# 源码/板级/链接脚本/库均取自 SDK 内的 components/ota, 不依赖外部 OTA 仓库;
# 应用工程配置由父工程用预处理器求值生成 ota_app_config.h 后以 -include 注入,
# 未注入时(单独编译本组件)使用 ../src/config/user_config.h 的默认值。

SDK_PATH ?= ../../..

include $(SDK_PATH)/utils/common_head.mk

OTA_CONFIG_DIR ?= ../src/config
PROJECT_NAME := ota_code

SECONDARY_FLASH := $(BUILD_DIR)/ota_image/ota_code.bin
SECONDARY_LIST := $(BUILD_DIR)/$(PROJECT_NAME).lst
OTA_MERGE_DIR := $(BUILD_DIR)/user_code
LTO_OPTION = -flto

LIBS := -lm

C_FLAGS += -march=rv32imafc -mabi=ilp32f -mcmodel=medlow -msmall-data-limit=8 -msave-restore -mfdiv $(O_OPTION) -fmessage-length=0 $(LTO_OPTION)
C_FLAGS += -fsigned-char -ffunction-sections -fdata-sections -fno-common -fno-delete-null-pointer-checks -fno-unroll-loops  -g -std=gnu11 -MMD -MP
C_FLAGS += -DCI_CONFIG_FILE=\"user_config.h\" -DCORE_ID=0
# OTA 固件始终运行在 OTA 分区布局上(主分区表 0x6000), 该宏同时决定
# flash_control 中 FILECONFIG_SPIFLASH_START_ADDR 的取值; 不能依赖组件配置的默认值,
# 否则会退化成非 OTA 布局的 0x2000, 读不到应用写入的主分区表
C_FLAGS += -DCI_OTA_ENABLE=1
# enum only cost 1 byte
C_FLAGS += -fshort-enums

# 应用工程配置头由父工程生成, 仅在传入时注入; 未传入(单独编译本组件)时用组件默认值
ifneq ($(OTA_APP_CONFIG_HEADER),)
C_FLAGS += -include $(OTA_APP_CONFIG_HEADER)
endif

# 组件自有目录优先搜索: 配置/流程层/支持层/板级
C_FLAGS += -I$(OTA_CONFIG_DIR) -I../src/app -I../src/port -I../board -I..

S_FLAGS := -march=rv32imafc -mabi=ilp32f -mcmodel=medlow -msmall-data-limit=8 -msave-restore -mfdiv $(O_OPTION) -fmessage-length=0 $(LTO_OPTION)
S_FLAGS += -fsigned-char -ffunction-sections -fdata-sections -fno-common -fno-delete-null-pointer-checks -fno-unroll-loops  -g -x assembler-with-cpp -MMD -MP
S_FLAGS += -I$(SDK_PATH)/components -I$(SDK_PATH)/driver/ci130x_chip_driver/inc
LD_FLAGS := -march=rv32imafc -mabi=ilp32f -mcmodel=medlow -msmall-data-limit=8 -msave-restore -mfdiv $(O_OPTION) -fmessage-length=0	$(LTO_OPTION)
LD_FLAGS += -fsigned-char -ffunction-sections -fdata-sections -fno-common -fno-delete-null-pointer-checks -fno-unroll-loops
LD_FLAGS += -g -T "../lds/ci130x.lds" -L"../lds" -L"../lib" -nostartfiles -Xlinker --gc-sections -Wl,-Map,"$(BUILD_DIR)/$(PROJECT_NAME).map" --specs=nano.specs

LD_FLAGS += -Wl,--wrap,memcmp
LD_FLAGS += -Wl,--wrap,memcpy
LD_FLAGS += -Wl,--wrap,memmove
LD_FLAGS += -Wl,--wrap,memset
LD_FLAGS += -Wl,--wrap,strcat
LD_FLAGS += -Wl,--wrap,strcmp
LD_FLAGS += -Wl,--wrap,strcpy
LD_FLAGS += -Wl,--wrap,strlen
LD_FLAGS += -Wl,--wrap,strncat
LD_FLAGS += -Wl,--wrap,strncmp
LD_FLAGS += -Wl,--wrap,strncpy
LD_FLAGS += -Wl,--wrap,strstr
LD_FLAGS += -Wl,--wrap,stpcpy
LD_FLAGS += -Wl,--wrap,stpncpy
LD_FLAGS += -Wl,--wrap,strnlen
LD_FLAGS += -Wl,--wrap,strtoul
LD_FLAGS += -Wl,--wrap,atol
LD_FLAGS += -Wl,--wrap,qsort
LD_FLAGS += -Wl,--wrap,malloc
LD_FLAGS += -Wl,--wrap,free
LD_FLAGS += -Wl,--wrap,vsnprintf
LD_FLAGS += -Wl,--wrap,sprintf
LD_FLAGS += -Wl,--wrap,sscanf
LD_FLAGS += -Wl,--wrap,abs
LD_FLAGS += -Wl,--wrap,isnan
LD_FLAGS += -Wl,--wrap,isinf
LD_FLAGS += -Wl,--wrap,cosf
LD_FLAGS += -Wl,--wrap,sinf
LD_FLAGS += -Wl,--wrap,tanf
LD_FLAGS += -Wl,--wrap,expf
LD_FLAGS += -Wl,--wrap,sqrtf
LD_FLAGS += -Wl,--wrap,fabsf
LD_FLAGS += -Wl,--wrap,logf
LD_FLAGS += -Wl,--wrap,log10f
LD_FLAGS += -Wl,--wrap,atoi

LD_FLAGS += -L$(SDK_PATH)/$(LIBS_PATH) -L$(SDK_PATH)/components/freertos/portable/GCC
LD_FLAGS += -L$(SDK_PATH)/components/asr/decoder -L$(SDK_PATH)/utils

all: secondary-outputs

# 单独编译与工程联动构建注入的配置头路径不同, .d 只记录已包含的文件,
# 路径切换时无法触发重编, 这里记录当前生效的配置头, 变化即整体重编
OTA_CONFIG_HEADER_USED := $(BUILD_DIR)/ota_app_config_header.used

ifneq ($(MAKECMDGOALS), clean)
-include $(BUILD_DIR)/source_file.mk

# .d 依赖只追踪源码/头文件, 感知不到编译选项变化; 本 makefile 也是选项来源, 变了就全部重编
$(OBJS): makefile $(OTA_CONFIG_HEADER_USED)

endif

$(OTA_CONFIG_HEADER_USED): FORCE
	@echo '$(strip $(OTA_APP_CONFIG_HEADER))' | $(CMDBOX) cmp -s - "$@" || echo '$(strip $(OTA_APP_CONFIG_HEADER))' > "$@"

.PHONY: FORCE
FORCE:

$(BUILD_DIR)/$(PROJECT_NAME).elf: $(OBJS) $(USER_OBJS) $(LIB_FILES) build/source_file.mk ../lds/ci130x.lds makefile
	@echo 'Building target: $@'
	@echo 'Invoking: GNU RISC-V Cross C++ Linker'
	$(CC_PREFIX)$(LD) $(LD_FLAGS) -o "$(BUILD_DIR)/$(PROJECT_NAME).elf" $(OBJS) $(USER_OBJS) $(LIBS)
	@echo 'Finished building target: $@'
	@echo ' '

# 打包成与 OTA 工程一致的镜像: [0]code.bin 为固件, [1]code.bin 为 OTA 工程的 libfbin.a
$(SECONDARY_FLASH): $(BUILD_DIR)/$(PROJECT_NAME).elf
	@echo 'Invoking: GNU RISC-V Cross Create Flash Image'
	@mkdir -p "$(dir $(SECONDARY_FLASH))" "$(OTA_MERGE_DIR)"
	$(CC_PREFIX)$(OC) -O binary "$<" "$(OTA_MERGE_DIR)/[0]code.bin"
	@cp "../lib/libfbin.a" "$(OTA_MERGE_DIR)/[1]code.bin"
	@$(SDK_PATH)/tools/ci-tool-kit merge user-file -i $(OTA_MERGE_DIR) > /dev/null
	@cp "$(OTA_MERGE_DIR)/user_code.bin" "$(SECONDARY_FLASH)"
	@$(RM) -f "$(OTA_MERGE_DIR)/[0]code.bin" "$(OTA_MERGE_DIR)/[1]code.bin" "$(OTA_MERGE_DIR)/user_code.bin"
	@echo 'Finished building: $@'
	@echo ' '

$(SECONDARY_LIST): $(BUILD_DIR)/$(PROJECT_NAME).elf
	@echo 'Invoking: GNU RISC-V Cross Create Listing'
	$(CC_PREFIX)$(OD) --demangle --disassemble --reloc --wide "$(BUILD_DIR)/$(PROJECT_NAME).elf" > "$(BUILD_DIR)/$(PROJECT_NAME).lst"
	$(CC_PREFIX)$(SIZE) --format=berkeley "$(BUILD_DIR)/$(PROJECT_NAME).elf"
	@echo 'Finished building: $@'
	@echo ' '

secondary-outputs: $(SECONDARY_FLASH) $(SECONDARY_LIST)

include $(SDK_PATH)/utils/common_tail.mk
