include $(ewokos)/system/platform/$(ARCH)/make.rule
SDK = $(ewokos)/system/build_$(ARCH)/$(HW)
OBJS = api.o module.o launch.o mem.o graph.o stream.o occupancy.o \
       kfatbin.o fatbin.o cubin.o backend.o image.o select.o

run: $(SRC)/run.c plan.h $(addprefix $(BOARD)/,$(OBJS))
	$(CC) $(CFLAGS) -Werror -I. -I$(RUNTIME)/kuda/libs/kuda/include -I$(SDK)/include -c $< -o run.o
	$(LD) -z norelro -Ttext=100 --wrap=g2d_get_version --wrap=v3d_upload_program \
	    --wrap=g2d_cl_dispatch --wrap=g2d_shm_alloc_phy run.o $(addprefix $(BOARD)/,$(OBJS)) \
	    -L$(SDK)/lib -lg2dclient $(EWOK_LIBC) -o $@
