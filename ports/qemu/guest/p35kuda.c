/* Deliberately require the actual KUDA V3D backend before creating a context. */
#include <kuda.h>
#include <unistd.h>
#include <sys/wait.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <ewoksys/dma.h>
#include <ewoksys/syscall.h>
#include <g2dclient/g2dclient.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CALL(expr) do { int rc_=(expr); if(rc_) { printf("P35 KUDA FAIL line=%d rc=%d\n",__LINE__,rc_); return 1; } } while (0)
enum { N=1027, W=N+8 };
static float a[W], b[W], out[W];
struct result {
    int scale,attempted,copied,bad,line,rc;
    unsigned off;
    uint32_t words[W], expect[W];
};
static struct result cases[3]={{.off=0},{.off=4},{.scale=1}};
#define STEP(expr) do { int status_=(expr); if(status_) { r->line=__LINE__; return status_; } } while(0)
static int run(CUmodule mod, struct result *r) {
    int scale=r->scale;
    unsigned off=r->off;
    r->attempted=1;
    r->bad=-1;
    int n=N;
    CUfunction fn;
    CUdeviceptr da,db,dc;
    float factor=-0.375f;
    STEP(kuModuleGetFunction(&fn,mod,scale?"scale_f32":"vec_add"));
    STEP(kuMemAlloc(&da,sizeof(a)));
    STEP(kuMemAlloc(&db,scale?sizeof(factor):sizeof(b)));
    if(!scale) STEP(kuMemAlloc(&dc,sizeof(out)));
    for(int i=0;i<W;i++){
        a[i]=(i%251-125)*0.25f;
        b[i]=(N-i)*0.5f;
        out[i]=-6543.0f;
    }
    STEP(kuMemcpyHtoD(da,a,sizeof(a)));
    STEP(kuMemcpyHtoD(db,scale?&factor:b,scale?sizeof(factor):sizeof(b)));
    if(!scale) STEP(kuMemcpyHtoD(dc,out,sizeof(out)));
    CUdeviceptr x=da+off,y=db+off,z=scale?da:dc+off;
    void *vec[]={&x,&y,&z,&n};
    void *mul[]={&x,&y,&n};
    int threads=scale?128:256;
    STEP(kuLaunchKernel(fn,(n+threads-1)/threads,1,1,threads,1,1,0,NULL,scale?mul:vec,NULL));
    STEP(kuCtxSynchronize());
    STEP(g2d_cl_finish());
    STEP(kuMemcpyDtoH(out,scale?da:dc,sizeof(out)));
    /* Capture all guards and actual words before any free or buffer reuse. */
    memcpy(r->words,out,sizeof(out));
    r->copied=1;
    for(int i=0;i<W;i++) {
        int inside=i>=(int)(off/4) && i<(int)(off/4)+n;
        float want=scale?(inside?a[i]*factor:a[i]):(inside?a[i]+b[i]:-6543.0f);
        memcpy(&r->expect[i],&want,4);
        if (r->words[i]!=r->expect[i] && r->bad<0) r->bad=i;
    }
    if (r->bad>=0) { r->line=__LINE__; return -1; }
    STEP(kuMemFree(da)); STEP(kuMemFree(db));
    if(!scale) STEP(kuMemFree(dc));
    return 0;
}

/* No output during the dispatch loop. Emit only completed readbacks, even
 * on a subsequent API error, and never claim success for a skipped case. */
static void report(int cleanup) {
    for(int j=0;j<3;j++) {
        const struct result *r=&cases[j];
        if(!r->attempted) continue;
        if(r->copied) {
            for (int i=0;i<W;i+=9) {
                const uint32_t *w=&r->words[i];
                printf("P35 readback %d %04d %08x%08x%08x%08x%08x%08x%08x%08x%08x\n",j,i,
                       w[0],w[1],w[2],w[3],w[4],w[5],w[6],w[7],w[8]);
            }
            if(r->bad>=0) printf("P35 KUDA mismatch case=%d i=%d got=%08x want=%08x\n",
                                 j,r->bad,r->words[r->bad],r->expect[r->bad]);
        }
        printf("P35 result case=%d copied=%d bad=%d line=%d rc=%d\n",j,r->copied,r->bad,r->line,r->rc);
    }
    for(int j=0;j<3;j++) {
        const struct result *r=&cases[j];
        if(!r->attempted) break;
        if(r->rc || !r->copied || r->bad!=-1) {
            printf("P35 KUDA FAIL case=%d line=%d rc=%d\n",j,r->line,r->rc);
            return;
        }
        printf("P35 op=%s off=%u checked=1027 guards=8\n",r->scale?"scale_f32":"vec_add",r->off);
    }
    if(cleanup) printf("P35 KUDA FAIL cleanup rc=%d\n",cleanup);
}
/* Negative requests use a valid program and deliberately invalid authority.
 * The daemon must reject before program validation or dispatch. */
static int submit(g2d_canvas_t c) {
    g2d_cl_program_req_t r;
    g2d_cl_program_req_init(&r,c);
    return g2d_cl_program(&r);
}
static int bounds(void) {
    enum { length=1012 };
    ewokos_addr_t addr=dma_alloc(length);
    if (!addr) return 1;
    FILE *f=fopen("/lib/kuda/pair.gpd","rb");
    if (!f || fread((void*)addr,1,length,f)!=length) return 1;
    fclose(f);
    g2d_canvas_t c=g2d_canvas_dma(addr,length,length/4,1);
    int unshared=submit(c);
    if (syscall2(0x355,addr,length+4)==1 || syscall2(0x355,addr,length)!=1) return 1;
    int excess=submit(g2d_canvas_dma(addr,length+4,length/4+1,1));
    int misaligned=submit(g2d_canvas_dma(addr+1,length,length/4,1));
    int id;
    uint32_t *shared;
    if(g2d_shm_alloc(length,&id,&shared)) return 1;
    memcpy(shared,(void*)addr,length);
    g2d_canvas_t shm=g2d_canvas(id,length,length/4,1);
    pid_t child=fork();
    if(child<0) return 1;
    if(child==0) {
        int dma_rc=submit(c), shm_rc=submit(shm);
        printf("P35 foreign dma=%d shm=%d\n",dma_rc,shm_rc);
        exit(dma_rc==-12 && shm_rc==-12?0:1);
    }
    int status=1;
    waitpid(child,&status,0);
    int valid=submit(c);
    if(valid<0) return 1;
    g2d_cl_program_free_req_t release={valid};
    CALL(g2d_cl_program_free(&release));
    dma_free(addr);
    int stale=submit(c);
    int too_big=submit(g2d_canvas(id,1028,257,1)); /* client aligned 1012 to 1024 */
    int wid=shmget(0x55110000+getpid(),length,0666|IPC_CREAT|IPC_EXCL);
    if (wid<=0) return 1;
    void *cached=shmat(wid,0,0);
    if (!cached || cached==(void*)-1) return 1;
    memcpy(cached,shared,length);
    int wb=submit(g2d_canvas(wid,length,length/4,1));
    shmdt(cached);
    shmctl(wid,IPC_RMID,NULL);
    printf("P35 shm excess=%d cacheable=%d\n",too_big,wb);
    if (too_big!=-12 || wb!=-12) return 1;
    shm.phy=4;
    int wrong=submit(shm);
    g2d_shm_free(shared);
    printf("P35 bounds private=%d excess=%d alignment=%d stale=%d forged=%d valid=%d child=%d\n",
           unshared,excess,misaligned,stale,wrong,valid,status);
    if(unshared!=-12 || excess!=-12 || misaligned!=-12 || stale!=-12 || wrong!=-12 ||
       WEXITSTATUS(status)) return 1;
    puts("P35 BOUNDS PASS");
    return 0;
}

int main(int argc,char **argv) {
    setvbuf(stdout,NULL,_IONBF,0);
    int force=(argc==2 && !strcmp(argv[1],"force-cpu"));
    if(force) setenv("V3D_ENABLE","0",1);
    uint32_t version=0;
    int probe=g2d_get_version(&version), count=0;
    CUdevice dev;
    char name[128]={0};
    CALL(kuInit(0));
    CALL(kuDeviceGetCount(&count));
    if(count==1) {
        CALL(kuDeviceGet(&dev,0));
        CALL(kuDeviceGetName(name,sizeof(name),dev));
    }
    printf("P35 kuda probe=%d version=%u count=%d device=%s forced=%d\n",probe,version,count,name,force);
    if(probe || version!=71 || count!=1 || strcmp(name,"VideoCore VII (V3D 7.1)") || force) {
        puts("P35 KUDA REJECT before context");
        return 2;
    }
    if(argc==2 && !strcmp(argv[1],"bounds")) return bounds();
    CUcontext ctx;
    CUmodule mod;
    CALL(kuCtxCreate(&ctx,0,dev));
    CALL(kuModuleLoad(&mod,"/lib/kuda/ops.v3d"));
    int failed=0;
    for (int i=0;i<3;i++) {
        cases[i].rc=run(mod,&cases[i]);
        if(cases[i].rc) { failed=1; break; }
    }
    /* Preserve fail-stop semantics for a terminal launch error. */
    int cleanup=0;
    if(!failed) {
        cleanup=kuModuleUnload(mod);
        if(!cleanup) cleanup=kuCtxDestroy(ctx);
    }
    report(cleanup);
    if(failed || cleanup) return 1;
    puts("P35 KUDA PASS");
    return 0;
}
