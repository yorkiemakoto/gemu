/* P2 pair_add fixture, two consecutive CL dispatches. Device output only. */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <g2dclient/g2dclient.h>
#define CHECK(x) do { if (!(x)) { printf("P35 PAIR FAIL line=%d\n",__LINE__); return 1; } } while(0)
enum { N=1003, W=1024, LOCAL=128, BYTES=1012 };
static uint32_t bits(float f) { uint32_t b; memcpy(&b,&f,4); return b; }
int main(void) {
    static uint32_t results[2][W];
    int ids[5];
    uint32_t *p[5], version=0;
    ewokos_addr_t pa[5];
    setvbuf(stdout,NULL,_IONBF,0);
    int rc=g2d_get_version(&version);
    printf("P35 pair probe=%d version=%u\n",rc,version);
    if (rc==-2 && !version) { puts("P35 PAIR REJECT no device"); return 2; }
    CHECK(!rc && version==71);
    for(int i=0;i<5;i++) CHECK(!g2d_shm_alloc_phy(W*4,&ids[i],&p[i],&pa[i]));
    FILE *f=fopen("/lib/kuda/pair.gpd","rb");
    CHECK(f && fread(p[4],1,BYTES,f)==BYTES && fgetc(f)==EOF);
    fclose(f);
    CHECK(p[4][0]==0x33445047 && p[4][1]==6);
    g2d_cl_program_req_t program;
    g2d_cl_program_req_init(&program,g2d_canvas(ids[4],BYTES,BYTES/4,1));
    int h=g2d_cl_program(&program);
    printf("P35 pair program=%d\n",h);
    CHECK(h>=0);
    g2d_cl_dispatch_req_t req;
    g2d_cl_dispatch_req_init(&req,h,8,1,1,LOCAL);
    req.num_args=3;
    for(int i=0;i<3;i++) {
        unsigned offset=(i==0)?4:0;
        req.args[i]=g2d_canvas_shm_subrange(ids[i],W*4,offset,W*4-offset);
        req.args[i].phy=pa[i];
    }
    p[3][0]=N; p[3][1]=LOCAL;
    req.num_uniforms=2;
    req.unif=g2d_canvas(ids[3],256,2,1);
    for(int pass=0;pass<2;pass++) {
        for(int i=0;i<3;i++) for(int j=0;j<W;j++) p[i][j]=0xdeadbeefu;
        for(int j=0;j<N;j++) {
            p[0][j+1]=bits((j%127-63+pass*7)*0.25f);
            p[1][j]=bits((j%37-18-pass*3)*0.125f);
        }
        __asm__ __volatile__("dsb sy" ::: "memory");
        rc=g2d_cl_dispatch(&req);
        int drained=rc? -1:g2d_cl_finish();
        printf("P35 pair pass=%d dispatch=%d finish=%d\n",pass,rc,drained);
        CHECK(rc==0 && drained==0);
        __asm__ __volatile__("dsb sy" ::: "memory");
        memcpy(results[pass],p[2],sizeof(results[pass]));
        for(int j=0;j<W;j++) {
            uint32_t want=j<N ? bits((j%127-63+pass*7)*0.25f+(j%37-18-pass*3)*0.125f) : 0xdeadbeefu;
            if(p[2][j]!=want) { printf("P35 mismatch %d got=%08x expected=%08x\n",j,p[2][j],want); return 1; }
        }
    }
    g2d_cl_program_free_req_t release={h};
    CHECK(g2d_cl_program_free(&release)==0);
    for(int i=0;i<5;i++) g2d_shm_free(p[i]);
    /* Keep the serial dump separate from asynchronous driver log records. */
    for(int pass=0;pass<2;pass++)
        for(int j=0;j<W;j+=8)
            printf("P35 words %d %04d %08x%08x%08x%08x%08x%08x%08x%08x\n",pass,j,
                results[pass][j],results[pass][j+1],results[pass][j+2],results[pass][j+3],results[pass][j+4],results[pass][j+5],results[pass][j+6],results[pass][j+7]);
    puts("P35 PAIR PASS checked=1003 guards=21 runs=2");
    return 0;
}
