include $(ewokos)/system/platform/$(ARCH)/make.rule
SDK=$(ewokos)/system/build_$(ARCH)/$(HW)
CFLAGS+=-I$(SDK)/include
capture: $(ARCH)/capture.o
	$(LD) -z norelro -Ttext=100 $< -L$(SDK)/lib -lg2dclient $(EWOK_LIBC) -o $@
