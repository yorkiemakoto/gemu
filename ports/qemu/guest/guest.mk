# Invoke from the generated guest source root. Use only the virt SDK.
ARCH = aarch64
HW = virt
include system/platform/aarch64/make.rule
P = hardwares/raspi5/system/libs
SDK = system/build_aarch64/virt
DEST = porting.qemu/system/build_aarch64
OBJ = ../obj
BSP_LFLAGS = -lbsp -larch_virt
CFLAGS += $(TEST_FLAGS) -I$(P)/videocore/include -I$(SDK)/include -Isystem/platform/aarch64/include/aarch64 -ffunction-sections -fdata-sections
LDFLAGS = -Ttext=100 -L$(SDK)/lib --gc-sections
DAEMON = $(OBJ)/g2dd.o $(OBJ)/bsp_g2d.o $(OBJ)/bsp_cl.o $(OBJ)/vc_cl.o $(OBJ)/vc_g2d.o $(OBJ)/v3d_3d.o $(OBJ)/v3d_g2d.o
VPATH = system/gui/drivers/g2dd:porting.qemu/system/libs/bsp/src:$(P)/bsp/src/cl:$(P)/videocore/src:../../tools

all: $(DEST)/drivers/virt/g2dd $(DEST)/bin/p35pair $(DEST)/bin/p35kuda

$(OBJ)/backend.o $(OBJ)/image.o: $(OBJ)/%.o: $(P)/kuda/src/%.c
	$(CC) $(CFLAGS) -Iprojects/kuda/libs/kuda/src -I$(P)/kuda/include -c $< -o $@
$(DEST)/bin/p35kuda: $(OBJ)/p35kuda.o $(OBJ)/backend.o $(OBJ)/image.o
	$(LD) $(LDFLAGS) $^ --start-group -lkuda -lg2dclient $(EWOK_LIBC) --end-group -o $@

$(OBJ)/bsp_cl.o: $(P)/bsp/src/cl/bsp_cl.c
	$(CC) $(CFLAGS) -c $< -o $@
$(OBJ)/%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@
$(DEST)/drivers/virt/g2dd: $(DAEMON)
	$(LD) $(LDFLAGS) $^ --start-group $(EWOK_LIB_GRAPH) $(EWOK_LIBC) --end-group -o $@
$(DEST)/bin/p35pair: $(OBJ)/p35pair.o
	$(LD) $(LDFLAGS) $^ -lg2dclient $(EWOK_LIBC) -o $@
-include $(wildcard $(OBJ)/*.d)
