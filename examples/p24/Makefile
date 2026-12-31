include $(ewokos)/system/platform/$(ARCH)/make.rule
SDK = $(ewokos)/system/build_$(ARCH)/$(HW)
CORE = $(RUNTIME)/kuda/libs/kuda
BSP = $(RUNTIME)/raspi5/system/libs/kuda
CFLAGS += -I$(CORE)/include -I$(CORE)/src -I$(BSP)/include -I$(SDK)/include
VPATH = $(SRC):$(SRC)/../../ports/kuda:$(CORE)/src:$(BSP)/src:$(BSP)/test
RUNTIME_OBJS = api.o module.o launch.o mem.o graph.o stream.o occupancy.o \
               kfatbin.o fatbin.o cubin.o backend.o image.o select.o monitor.o
all: kuda_graph kuda_check
api.o: CFLAGS += -DkuInit=kuda_native_init
graph_app.o: $(BSP)/test/graph.c
	$(CC) $(CFLAGS) -c $< -o $@
%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@
kuda_graph: graph_app.o $(RUNTIME_OBJS)
kuda_check: check.o $(RUNTIME_OBJS)
kuda_batch: batch.o batch_monitor.o $(filter-out monitor.o,$(RUNTIME_OBJS))
	$(LD) -z norelro -Ttext=100 --wrap=g2d_get_version --wrap=v3d_upload_program --wrap=g2d_cl_dispatch \
	    --wrap=g2d_shm_alloc_phy $^ -L$(SDK)/lib -lg2dclient $(EWOK_LIBC) -o $@
batch.o: $(SRC)/check.c
	$(CC) $(CFLAGS) -DGEMU_BATCH -c $< -o $@
batch_monitor.o: $(SRC)/monitor.c
	$(CC) $(CFLAGS) -DGEMU_BATCH -c $< -o $@
kuda_graph kuda_check:
	$(LD) -z norelro -Ttext=100 --wrap=g2d_get_version --wrap=v3d_upload_program --wrap=g2d_cl_dispatch \
	    $^ -L$(SDK)/lib -lg2dclient $(EWOK_LIBC) -o $@

-include $(RUNTIME_OBJS:.o=.d) graph_app.d check.d batch.d batch_monitor.d
