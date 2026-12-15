#===========================================================
# OTA 升级固件联动构建(全部使用相对路径)
#
#   编译树   : SDK 内自包含的 components/ota(源码/板级/库/链接脚本),
#              不依赖外部 OTA 工程仓库
#   配置     : 构建时用预处理器求值应用工程 user_config.h, 生成
#              build/ota_app_config.h 后 -include 给 OTA 子工程
#   输出     : <工程>/firmware/ota_code/ota_code.bin
#   增量     : 每次构建重新求值配置(一次预处理), 是否重编交给 OTA 子工程的 .d 依赖
#   使能开关 : 工程 user_config.h 中的 CI_OTA_ENABLE
#
# 本文件由 projects/<工程>/project_file/makefile 引入, 引入前需已定义:
#   PROJECT_ALG_DIR   工程根目录(相对 project_file, 即 ..)
#===========================================================

# 本文件在工程 makefile 的 all 规则之前展开; CI_OTA_ENABLE=0 时下面没有 all 规则,
# 文件末尾的 clean 会成为第一个普通目标并被当成默认目标(无参 make 变成 clean),
# 这里显式固定为 all
.DEFAULT_GOAL := all

OTA_PRJ_DIR := $(SDK_PATH)/components/ota/project_file
OTA_PRJ_BUILD_DIR := $(OTA_PRJ_DIR)/build
OTA_CONFIG_PROBE := $(OTA_PRJ_DIR)/ota_app_config_probe.c
OTA_CONFIG_PROBE_OUT := $(OTA_PRJ_BUILD_DIR)/ota_app_config_probe.i
OTA_CONFIG_HEADER := $(OTA_PRJ_BUILD_DIR)/ota_app_config.h
OTA_PROJECT_NAME ?= ota_code
OTA_APP_USER_CONFIG ?= $(PROJECT_ALG_DIR)/app/app_main/user_config.h
# FIRMWARE_PATH 由 utils/common_firmware.mk 在本 makefile 末尾才定义,
# 这里必须用递归赋值, 否则立即展开得到空值, 产物会落到盘符根目录
OTA_OUTPUT_DIR = $(FIRMWARE_PATH)/ota_code

ifneq ($(MAKECMDGOALS), clean)
ifneq ($(wildcard $(OTA_APP_USER_CONFIG)),)

CI_OTA_ENABLE_VAL := $(shell $(CMDBOX) awk '/^[ \t]*\#[ \t]*define[ \t]+CI_OTA_ENABLE([ \t]|$$)/ { sub(/^[ \t]*\#[ \t]*define[ \t]+CI_OTA_ENABLE/, ""); sub(/\/[\/\*].*$$/, ""); gsub(/[() \t]/, ""); print; exit }' $(OTA_APP_USER_CONFIG))

ifeq ($(CI_OTA_ENABLE_VAL),1)

# OTA 镜像构建入口: 每次构建都重新求值应用配置。
# 探针只是一次预处理, 子工程输入未变时子 make 直接空转, 开销很小;
# 这样不必维护依赖表, 也不会因为依赖漏项(工程头文件/find 失败)导致改了配置却不重建。
OTA_BUILD := ota-code

all: $(OTA_BUILD)
firmware: $(OTA_BUILD)

# 探针只做文本求值(输出 OTA_MARK_* 行), 告警不影响结果;
# 复用工程真实 C_FLAGS, 保证探针与固件编译的宏环境一致(user_config 的互斥 #error 不会被误触发);
# -DCI_CONFIG_FILE 已由工程 C_FLAGS 提供, 这里不再重复传入; 工程 makefile 变更时需重新求值
.PHONY: $(OTA_BUILD)
$(OTA_BUILD):
	@echo 'Building OTA component'
	@mkdir -p "$(OTA_PRJ_BUILD_DIR)"
	$(CC_PREFIX)$(CC) -E -P -w \
		-I"$(SDK_PATH)/driver/ci130x_chip_driver/inc" \
		-I"$(SDK_PATH)/system" \
		-I"$(dir $(OTA_APP_USER_CONFIG))" \
		$(filter-out -MMD -MP,$(C_FLAGS)) \
		"$(OTA_CONFIG_PROBE)" -o "$(OTA_CONFIG_PROBE_OUT)"
	@$(CMDBOX) awk '\
		/^OTA_COMMENT/ { \
			sub(/^OTA_COMMENT[ \t]*/, ""); \
			print "/* " $$0 " */"; \
		} \
		/^OTA_MARK_/ { \
			name = $$1; \
			sub(/^OTA_MARK_/, "", name); \
			$$1 = ""; \
			sub(/^[ \t]+/, ""); \
			print "#define " name " " $$0; \
		}' "$(OTA_CONFIG_PROBE_OUT)" > "$(OTA_CONFIG_HEADER).tmp"
	@if $(CMDBOX) cmp -s "$(OTA_CONFIG_HEADER).tmp" "$(OTA_CONFIG_HEADER)"; then \
		$(RM) -f "$(OTA_CONFIG_HEADER).tmp"; \
	else \
		mv -f "$(OTA_CONFIG_HEADER).tmp" "$(OTA_CONFIG_HEADER)"; \
	fi
	@"$(MAKE)" -C "$(OTA_PRJ_DIR)" PROJECT_NAME="$(OTA_PROJECT_NAME)" \
		OTA_APP_CONFIG_HEADER="$(OTA_CONFIG_HEADER)" || exit 1
	@mkdir -p "$(OTA_OUTPUT_DIR)"
	@if $(CMDBOX) cmp -s "$(OTA_PRJ_DIR)/build/ota_image/ota_code.bin" "$(OTA_OUTPUT_DIR)/ota_code.bin"; then \
		echo 'OTA image unchanged, keep existing ota_code.bin'; \
	else \
		cp "$(OTA_PRJ_DIR)/build/ota_image/ota_code.bin" "$(OTA_OUTPUT_DIR)/ota_code.bin"; \
	fi

endif
endif
endif

# make clean 扩展: 同步清理 OTA 组件的编译产物
clean: clean-ota-code

.PHONY: clean-ota-code
clean-ota-code:
	@"$(MAKE)" -C "$(OTA_PRJ_DIR)" clean PROJECT_NAME="$(OTA_PROJECT_NAME)" || true
