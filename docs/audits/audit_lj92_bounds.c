#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../../engine/src/lj92.h"

static int build_lj92(uint8_t **out, size_t *outlen, int w, int h, int comps, int bits, int value) {
    int pred0 = 1 << (bits-1);
    int first_diff = value - pred0;
    int first_sym = 0;
    int absd = first_diff < 0 ? -first_diff : first_diff;
    while (absd > 0) { first_sym++; absd >>= 1; }
    uint8_t bits_table[16]; memset(bits_table,0,sizeof(bits_table));
    uint8_t vals[2]; int nvals=0;
    if (first_sym == 0) { bits_table[0]=1; vals[0]=0; nvals=1; }
    else { bits_table[0]=2; vals[0]=0; vals[1]=(uint8_t)first_sym; nvals=2; }
    size_t cap = 1024 + (size_t)w*h*comps*8;
    uint8_t *buf = (uint8_t*)malloc(cap);
    size_t p=0;
    #define PUT16(x) do{buf[p++]=(uint8_t)((x)>>8); buf[p++]=(uint8_t)(x);}while(0)
    #define PUT(x) do{buf[p++]=(uint8_t)(x);}while(0)
    PUT(0xFF); PUT(0xD8);
    PUT(0xFF); PUT(0xC3);
    PUT16(8 + 3*comps);
    PUT(bits); PUT16(h); PUT16(w); PUT(comps);
    for(int c=0;c<comps;c++){ PUT(c+1); PUT(0x11); PUT(0); }
    PUT(0xFF); PUT(0xC4);
    PUT16(3 + 16 + nvals);
    PUT(0x00);
    for(int i=0;i<16;i++) PUT(bits_table[i]);
    for(int i=0;i<nvals;i++) PUT(vals[i]);
    PUT(0xFF); PUT(0xDA);
    PUT16(6 + 2*comps);
    PUT(comps);
    for(int c=0;c<comps;c++){ PUT(c+1); PUT(0x00); }
    PUT(1); PUT(0); PUT(0);
    uint32_t bb=0; int bn=0;
    #define EMIT_BIT(b) do{ bb=(bb<<1)|((b)&1); bn++; if(bn==8){ buf[p++]=(uint8_t)bb; if((uint8_t)bb==0xFF) buf[p++]=0x00; bb=0; bn=0; } }while(0)
    #define EMIT_BITS(v,n) do{ for(int _i=(n)-1;_i>=0;_i--) EMIT_BIT(((v)>>_i)&1); }while(0)
    #define EMIT_SYM(sym) do{ if(first_sym==0){ EMIT_BIT(0); } else { if((sym)==0) EMIT_BIT(0); else EMIT_BIT(1); } }while(0)
    int first=1;
    for(int row=0;row<h;row++){
        for(int col=0;col<w;col++){
            for(int c0=0;c0<comps;c0++){
                int diff = 0;
                if(first){ diff = first_diff; first=0; }
                int sym = 0; int ad = diff<0?-diff:diff;
                while(ad>0){ sym++; ad>>=1; }
                EMIT_SYM(sym);
                if(sym>0){
                    uint32_t vv = (diff < 0) ? (uint32_t)(diff + ((1<<sym)-1)) : (uint32_t)diff;
                    EMIT_BITS(vv & ((1u<<sym)-1), sym);
                }
            }
        }
    }
    if(bn>0){ bb <<= (8-bn); buf[p++]=(uint8_t)bb; if((uint8_t)bb==0xFF) buf[p++]=0x00; }
    PUT(0xFF); PUT(0xD9);
    while(p<64) buf[p++]=0x00;
    *out=buf; *outlen=p;
    return 0;
}

static int decode_mem(const uint8_t *buf,size_t len,int **out,int *w,int *h){
    sl_lj92_decoder_t dec; size_t nd=0;
    if(sl_lj92_decoder_init(&dec,buf,len)!=0) return -1;
    size_t total=(size_t)dec.header.width*dec.header.height*dec.header.components;
    int *s=(int*)malloc(total*sizeof(int));
    if(!s) return -1;
    if(sl_lj92_decode_all(&dec,s,total,&nd)!=0){free(s);return -1;}
    *out=s; *w=dec.header.width*dec.header.components; *h=dec.header.height; return 0;
}

static int decode_file(const char *path,unsigned off,unsigned len,size_t bsz,int **out,int *w,int *h){
    sl_lj92_decoder_t dec; size_t nd=0;
    if(sl_lj92_decoder_init_file(&dec,path,off,len,bsz)!=0) return -1;
    size_t total=(size_t)dec.header.width*dec.header.height*dec.header.components;
    int *s=(int*)malloc(total*sizeof(int));
    if(!s){sl_lj92_decoder_close(&dec);return -1;}
    if(sl_lj92_decode_all(&dec,s,total,&nd)!=0){free(s);sl_lj92_decoder_close(&dec);return -1;}
    *out=s; *w=dec.header.width*dec.header.components; *h=dec.header.height; sl_lj92_decoder_close(&dec); return 0;
}

int main(void){
    int fail=0, pass=0;
    int sizes[][4]={{2,2,1,8},{1,1,1,12},{64,64,1,12},{8,8,2,12},{3596,1,1,12},{16,16,1,14}};
    for(int t=0;t<6;t++){
        int W=sizes[t][0],H=sizes[t][1],C=sizes[t][2],B=sizes[t][3];
        int val = (1<<(B-1));
        uint8_t *buf=NULL; size_t len=0;
        if(build_lj92(&buf,&len,W,H,C,B,val)!=0){printf("build fail\n");fail++;continue;}
        char path[256]; snprintf(path,sizeof(path),"/tmp/audit_%d.lj92",t);
        FILE *f=fopen(path,"wb"); fwrite(buf,1,len,f); fclose(f);
        int *ref=NULL,rw=0,rh=0;
        if(decode_mem(buf,len,&ref,&rw,&rh)!=0){printf("ref fail t=%d\n",t);fail++;free(buf);continue;}
        size_t bufsz[] = {4,16,64,256,1024,4096,65536,0};
        for(int bi=0;bufsz[bi];bi++){
            int *got=NULL,gw=0,gh=0;
            if(decode_file(path,0,(unsigned)len,bufsz[bi],&got,&gw,&gh)!=0){
                printf("FAIL t=%d bsz=%zu decode\n",t,bufsz[bi]); fail++;
            } else if(gw!=rw||gh!=rh||memcmp(ref,got,(size_t)rw*rh*sizeof(int))!=0){
                printf("FAIL t=%d bsz=%zu mismatch\n",t,bufsz[bi]); fail++;
            } else { pass++; }
            free(got);
        }
        free(ref); free(buf);
    }
    printf("audit_bounds: %d pass, %d fail\n",pass,fail);
    return fail?1:0;
}
