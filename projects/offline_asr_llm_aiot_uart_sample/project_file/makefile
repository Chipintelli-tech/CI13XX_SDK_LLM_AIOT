
SDK_PATH ?= ../../..

# 算法功能配置文件: 每个工程独立拥有(存放于本工程根目录, 即 app 的上一级目录),
# 不再共用 system/user_alg_config.mk
PROJECT_ALG_DIR    := ..
USER_ALG_CONFIG_MK := $(PROJECT_ALG_DIR)/user_alg_config.mk
include $(USER_ALG_CONFIG_MK)
include $(SDK_PATH)/utils/common_head.mk

# OTA 组件联动构建(CI_OTA_ENABLE=1 时编译 ota_code.bin);
# 在 all 规则之前引入, 使 OTA 镜像先于应用编译/链接产出
include $(SDK_PATH)/utils/ota_component.mk

#---音频上传云端接口类型: #1-串口输出  2-hpout输出  3-iis输出 (不可修改)
AUDIO_UPLOAD_TYPE              := 1
#---单麦就近唤醒:1-开启/0-关闭
USE_PWK_ENABLE                 := 0
#---意图数量(不可修改，目前离在线工程不支持多意图)
MULT_INTENT                    := 1
#---播放器类型: 0-精简播放器(相比老播放器节约内存15KB,功能简单) 1-老播放器(占内存较多，功能完善)
USE_AUDIO_PLAYER_TYPE          := 0
#算法功能编译配置
ifeq ($(USE_ASR), 1)
	C_FLAGS += -DCINN_MAX_CHA_NUM=1   -DNO_ASR_FLOW=0
else
	C_FLAGS += -DNO_ASR_FLOW=1
endif
ifeq ($(USE_ANY_MIC), 1)
C_FLAGS += -DUSE_DUAL_MIC_ANY=1 -DHOST_CODEC_CHA_NUM=2  -DOFFLINE_DUAL_MIC_ALG_SUPPORT=1
endif
ifeq ($(USE_AEC), 1)
C_FLAGS += -DUSE_AEC_MODULE=1 -DMULT_INTENT=$(MULT_INTENT) -DHOST_CODEC_CHA_NUM=2
endif
ifeq ($(USE_CWSL), 1)
C_FLAGS += -DUSE_CWSL=1 -DMULT_INTENT=$(MULT_INTENT)
endif
ifeq ($(USE_NN_DENOISE), 1) 
C_FLAGS += -DUSE_NN_DENOISE=1 -DMULT_INTENT=$(MULT_INTENT)
endif
ifeq ($(USE_NN_VAD), 1) 
C_FLAGS += -DUSE_NN_VAD=1
endif
ifeq ($(USE_TRA_DENOISE), 1) 
C_FLAGS += -DUSE_TRA_DENOISE=1 -DMULT_INTENT=$(MULT_INTENT)
endif
ifeq ($(USE_NN_DOA), 1)
C_FLAGS += -DUSE_NN_DOA=1 -DOFFLINE_DUAL_MIC_ALG_SUPPORT=1 -DHOST_CODEC_CHA_NUM=2 -DMULT_INTENT=$(MULT_INTENT)
USE_DECODE_FRM := 1
endif
ifeq ($(USE_GCC_DOA), 1)
C_FLAGS += -DUSE_GCC_DOA=1  -DOFFLINE_DUAL_MIC_ALG_SUPPORT=1 -DHOST_CODEC_CHA_NUM=2 -DMULT_INTENT=$(MULT_INTENT)
endif
ifeq ($(USE_IIS_RECORD), 1)
C_FLAGS += -DUSE_IIS1_OUT_PRE_RSLT_AUDIO=1
endif

ifeq ($(USE_BF), 1)
	LIBS += -lasr_host_use_deepse_v2 
else
	LIBS += -lasr_host_dis_deepse_v2 
endif

ifeq ($(USE_NN_VAD), 1) 
ifeq ($(USE_NN_DENOISE), 0) 
$(error "err USE_NN_VAD must USE_NN_DENOISE!!!")
endif
endif

ifeq ($(USE_AUDIO_PLAYER_TYPE), 0)
	C_FLAGS += -DSIMPLE_AUDIO_PLAYER_ENABLE=1
else
	C_FLAGS += -DSIMPLE_AUDIO_PLAYER_ENABLE=0
endif
ifeq ($(USE_PWK_ENABLE), 1)
	USE_DECODE_FRM := 1
	C_FLAGS += -DUSE_PWK=1
else
	C_FLAGS += -DUSE_PWK=0
endif
ifeq ($(USE_ALC_AUTO_SWITCH_MODULE), 1)
	C_FLAGS += -DUSE_ALC_AUTO_SWITCH_MODULE=1
else
	C_FLAGS += -DUSE_ALC_AUTO_SWITCH_MODULE=0
endif
ifeq ($(MULT_INTENT), 1)
	C_FLAGS += -DMULT_INTENT=1

else
	C_FLAGS += -DMULT_INTENT=$(MULT_INTENT) -DDEFAULT_STOP_SILCNT=15 -DASR_FE_REDUCE_MEM=1 -DMAX_STOP_VAD_FRM=60
#多意图需要使用帧长统计功能
	USE_DECODE_FRM := 1
endif

ifeq ($(USE_NN_VAD), 1) 
ifeq ($(USE_NN_DENOISE), 0) 
$(error "err USE_NN_VAD must USE_NN_DENOISE!!!")
endif
endif

# cias_opus与cias_speex存在同名头文件(arch.h/modes.h/os_support.h/stack_alloc.h/kiss_fft.h)，
# 这里把opus的搜索路径放在最前，避免未启用opus时被speex的同名头覆盖导致编译失败
C_FLAGS += -I$(SDK_PATH)/components/cias_opus/celt \
           -I$(SDK_PATH)/components/cias_opus/src \
           -I$(SDK_PATH)/components/cias_opus/silk \
           -I$(SDK_PATH)/components/cias_opus/silk/fixed \
           -I$(SDK_PATH)/components/cias_opus/silk/float \
           -I$(SDK_PATH)/components/cias_opus/include

# cias_opus的源文件在未启用opus时同样会被编译(source_file.prj中固定列出)，
# 因此这些opus编译宏必须全局提供，否则会报 OPUS_BUILD/临时内存分配模式 未定义错误。
# speex的FIXED_POINT已在speex_user_config.h中定义，这里保持一致，不会改变speex的编译模式。
C_FLAGS += -DOPUS_BUILD
C_FLAGS += -DVAR_ARRAYS
C_FLAGS += -DDISABLE_FLOAT_API
C_FLAGS += -DFIXED_POINT
C_FLAGS += -DHAVE_CONFIG_H
C_FLAGS += -DSMALL_FOOTPRINT

ifeq ($(AIOT_AUDIO_COMPRESS_TYPE), 1)
LIBS += -lspeex
C_FLAGS += -I$(SDK_PATH)/components/cias_speex/include/speex -I$(SDK_PATH)/components/cias_speex/include/ogg -I$(SDK_PATH)/components/cias_speex/include -I$(SDK_PATH)/components/cias_speex/libspeex -I$(SDK_PATH)/components/cias_speex/port	   
C_FLAGS += -DAUDIO_COMPRESS_SPEEX_ENABLE=1 -DAUDIO_DATA_UPLOAD_BY_UART=1
else ifeq ($(AIOT_AUDIO_COMPRESS_TYPE), 2)    
# LIBS += -lopus
# C_FLAGS += -I$(SDK_PATH)/components/cias_opus/src/ -I$(SDK_PATH)/components/cias_opus/silk/float  -I$(SDK_PATH)/components/cias_opus/celt -I$(SDK_PATH)/components/cias_opus/include -I$(SDK_PATH)/projects/libopus/src -I$(SDK_PATH)/components/cias_opus/silk -I$(SDK_PATH)/components/cias_opus/silk/fixed/ 		   
C_FLAGS += -DAUDIO_COMPRESS_OPUS_ENABLE=1 -DAUDIO_DATA_UPLOAD_BY_UART=1
else ifeq ($(AIOT_AUDIO_COMPRESS_TYPE), 3)
C_FLAGS += -DAUDIO_COMPRESS_G722_ENABLE=1 -DAUDIO_DATA_UPLOAD_BY_UART=1
else ifeq ($(AIOT_AUDIO_COMPRESS_TYPE), 4)
C_FLAGS += -DAUDIO_COMPRESS_RECORD_DISABLE=1 -DAUDIO_DATA_UPLOAD_BY_UART=1
else ifeq ($(AIOT_AUDIO_COMPRESS_TYPE), 0)
C_FLAGS += -DAUDIO_DATA_UPLOAD_BY_UART=0
else
$(error "error:请配置正确的AIOT_AUDIO_COMPRESS_TYPE参数!!!")
endif

ifeq ($(AIOT_AUDIO_DECOMPRESS_TYPE), 1)
C_FLAGS += -DNET_AUDIO_PLAY_BY_MP3=1 -DAUDIO_DATA_PLAY_BY_UART=1
else ifeq ($(AIOT_AUDIO_DECOMPRESS_TYPE), 2)    
C_FLAGS += -DNET_AUDIO_PLAY_BY_OPUS=1 -DAUDIO_DATA_PLAY_BY_UART=1
else ifeq ($(AIOT_AUDIO_DECOMPRESS_TYPE), 3)    
C_FLAGS += -DNET_AUDIO_PLAY_BY_G722=1 -DAUDIO_DATA_PLAY_BY_UART=1
else ifeq ($(AIOT_AUDIO_DECOMPRESS_TYPE), 4)    
C_FLAGS += -DNET_AUDIO_PLAY_BY_PCM=1 -DAUDIO_DATA_PLAY_BY_UART=1
else ifeq ($(AIOT_AUDIO_DECOMPRESS_TYPE), 0)
C_FLAGS += -DAUDIO_DATA_PLAY_BY_UART=0
else
$(error "error:请配置正确的AIOT_AUDIO_DECOMPRESS_TYPE参数!!!")
endif




ifeq ($(AUDIO_UPLOAD_TYPE), 1)
C_FLAGS += -DUSE_AUDIO_UPLOAD_BY_UART=1 -DUSE_AUDIO_UPLOAD_BY_HPOUT=0 -DUSE_AUDIO_UPLOAD_BY_IIS=0
else ifeq ($(AUDIO_UPLOAD_TYPE), 2)
C_FLAGS += -DUSE_AUDIO_UPLOAD_BY_HPOUT=1 -DUSE_AUDIO_UPLOAD_BY_UART=0 -DUSE_AUDIO_UPLOAD_BY_IIS=0
else ifeq ($(AUDIO_UPLOAD_TYPE), 3)
C_FLAGS += -DUSE_AUDIO_UPLOAD_BY_IIS=1 -DUSE_AUDIO_UPLOAD_BY_UART=0 -DUSE_AUDIO_UPLOAD_BY_HPOUT=0
else
$(error "error:请配置正确的AUDIO_UPLOAD_TYPE参数!!!")
endif



ALG_PRO_LINK_LDS := ../lds/ci130x_asr_alg_mcu.lds
LIB_BNPU_CORE_ALG_PRO := ci130x_asr_alg_bnpu.a
SECONDARY_FLASH := ../firmware/user_code/[0]code.bin 
SECONDARY_LIST := $(BUILD_DIR)/$(PROJECT_NAME).lst
LTO_OPTION = -flto

LIBS += -lm

C_FLAGS += -march=rv32imafc -mabi=ilp32f -mcmodel=medlow -msmall-data-limit=8 -msave-restore -mfdiv $(O_OPTION) -fmessage-length=0 $(LTO_OPTION)
C_FLAGS += -fsigned-char -ffunction-sections -fdata-sections -fno-common -fno-delete-null-pointer-checks -fno-unroll-loops  -g -std=gnu11 -MMD -MP
C_FLAGS += -DCI_CONFIG_FILE=\"user_config.h\" -DCORE_ID=0
# enum only cost 1 byte
C_FLAGS += -fshort-enums
S_FLAGS := -march=rv32imafc -mabi=ilp32f -mcmodel=medlow -msmall-data-limit=8 -msave-restore -mfdiv $(O_OPTION) -fmessage-length=0 $(LTO_OPTION)
S_FLAGS += -fsigned-char -ffunction-sections -fdata-sections -fno-common -fno-delete-null-pointer-checks -fno-unroll-loops  -g -x assembler-with-cpp -MMD -MP
S_FLAGS += -I$(SDK_PATH)/components -I$(SDK_PATH)/driver/ci130x_chip_driver/inc
LD_FLAGS := -march=rv32imafc -mabi=ilp32f -mcmodel=medlow -msmall-data-limit=8 -msave-restore -mfdiv $(O_OPTION) -fmessage-length=0	$(LTO_OPTION)
LD_FLAGS += -fsigned-char -ffunction-sections -fdata-sections -fno-common -fno-delete-null-pointer-checks -fno-unroll-loops
LD_FLAGS += -g -T "$(ALG_PRO_LINK_LDS)"  -nostartfiles -Xlinker  --gc-sections -Wl,-Map,"$(BUILD_DIR)/$(PROJECT_NAME).map" --specs=nano.specs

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
LD_FLAGS += -Wl,--wrap,isnanf
LD_FLAGS += -Wl,--wrap,isnan
LD_FLAGS += -Wl,--wrap,isinf
LD_FLAGS += -Wl,--wrap,isinff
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

ifneq ($(MAKECMDGOALS), clean)
-include $(BUILD_DIR)/source_file.mk

ifeq ($(USE_DECODE_FRM), 1)
LIB_FILES += $(SDK_PATH)/$(LIBS_PATH)/libcikd_pro_cwsl_use_frm.a
LIBS += -lcikd_pro_cwsl_use_frm
else
LIB_FILES += $(SDK_PATH)/$(LIBS_PATH)/libcikd_pro_cwsl_dis_frm.a
LIBS += -lcikd_pro_cwsl_dis_frm
endif

endif

#===========================================================
# BNPU 核心算法库联动构建(每个工程独立):
# 算法配置(../user_alg_config.mk)、配置快照(../config.a) 与
# 算法库(../ci130x_asr_alg_bnpu.a) 均归本工程所有, 联动逻辑见
# utils/bnpu_alg_lib.mk
#===========================================================
include $(SDK_PATH)/utils/bnpu_alg_lib.mk

$(BUILD_DIR)/$(PROJECT_NAME).elf: $(OBJS) $(USER_OBJS) build/source_file.mk $(LIB_FILES) $(ALG_PRO_LINK_LDS)  makefile 
	@echo 'Building target: $@'
	@echo 'Invoking: GNU RISC-V Cross C++ Linker'
	$(CC_PREFIX)$(LD) $(LD_FLAGS)  -o "$(BUILD_DIR)/$(PROJECT_NAME).elf" $(OBJS) $(USER_OBJS) $(LIBS)
	@echo 'Finished building target: $@'
	@echo ' '

$(SECONDARY_FLASH): $(BUILD_DIR)/$(PROJECT_NAME).elf
	@echo 'Inving: GNU RISC-V Cross Create Flash Image'
	@mkdir -p ../firmware/user_code && $(CC_PREFIX)$(OC) -O binary "$(BUILD_DIR)/$(PROJECT_NAME).elf"  $(SECONDARY_FLASH)
	@cp $(BNPU_ALG_LIB_FILE) ../firmware/user_code/[1]code.bin
	@$(SDK_PATH)/tools/ci-tool-kit merge user-file -i ../firmware/user_code > /dev/null
	@rm ../firmware/user_code/[1]code.bin
	@echo 'Finished building: $@'
	@echo ' '
	
$(BUILD_DIR)/$(PROJECT_NAME).lst: $(BUILD_DIR)/$(PROJECT_NAME).elf
	@echo 'Invoking: GNU RISC-V Cross Create Listing'
	$(CC_PREFIX)$(OD) --demangle --disassemble --reloc --wide "$(BUILD_DIR)/$(PROJECT_NAME).elf" > "$(BUILD_DIR)/$(PROJECT_NAME).lst"
	$(CC_PREFIX)$(SIZE) --format=berkeley "$(BUILD_DIR)/$(PROJECT_NAME).elf"
	@echo 'Finished building: $@'
	@echo ' '



secondary-outputs: $(ALG_PRO_LINK_LDS) $(SECONDARY_FLASH) $(SECONDARY_LIST) 


include $(SDK_PATH)/utils/common_tail_mcu.mk
include $(SDK_PATH)/utils/common_tail.mk
