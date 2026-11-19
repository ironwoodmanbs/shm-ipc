# Supply the schema generated from the consuming device's own IDL.
ifeq ($(strip $(SHM_IPC_GENERATED_INCLUDE_DIR)),)
$(error Set SHM_IPC_GENERATED_INCLUDE_DIR to the generated device include directory)
endif
ifeq ($(wildcard $(SHM_IPC_GENERATED_INCLUDE_DIR)/shm_ipc_schema.h),)
$(error No generated shm_ipc_schema.h in SHM_IPC_GENERATED_INCLUDE_DIR)
endif

obj-m += shm_ipc_device.o
ccflags-y += -I$(src)/../../../include
ccflags-y += -I$(src)/../../imx6sx/include
ccflags-y += -I$(SHM_IPC_GENERATED_INCLUDE_DIR)
