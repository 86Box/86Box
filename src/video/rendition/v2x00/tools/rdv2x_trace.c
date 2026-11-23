/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-000/031/032/034: single-clock CSV trace driver for the
 * STANDALONE research core, NOT a 86Box device or silicon timing capture.
 * Consumes raw big-endian RISC instruction bytes; never invents firmware.
 */
#include "rdv2x/device.h"
#include "rdv2x/timing.h"
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct waits { uint32_t fetch, data; } waits;
static rdv_result inject(void *user,const rdv_timing_request *req,
                         uint32_t *extra){
    const waits *w=(const waits *)user;
    *extra=req->kind==RDV_ACCESS_INSTRUCTION?w->fetch:w->data;
    return RDV_OK;
}
static int number(const char *s,uint32_t *v){
    char *end;unsigned long x;
    errno=0;x=strtoul(s,&end,0);
    if(errno||end==s||*end||x>UINT32_MAX)return 0;
    *v=(uint32_t)x;return 1;
}
static int load_file(const char *name,uint8_t *memory,size_t cap,int exact){
    FILE *f;long n;
    size_t read_size;
    f=fopen(name,"rb");
    if(!f){fprintf(stderr,"Cannot open %s\n",name);return 0;}
    if(fseek(f,0,SEEK_END)!=0 || (n=ftell(f))<0 ||
       (size_t)n>cap || (exact && (size_t)n!=cap) ||
       fseek(f,0,SEEK_SET)!=0){
        fprintf(stderr,"Invalid image size for %s (limit %zu)\n",name,cap);
        fclose(f);return 0;
    }
    read_size=(size_t)n;
    if(fread(memory,1,read_size,f)!=read_size){
        fprintf(stderr,"Short read: %s\n",name);fclose(f);return 0;
    }
    fclose(f);
    if(read_size>=4 && !memcmp(memory,"\177ELF",4)){
        fprintf(stderr,"ELF .UC is not raw RISC instructions; an ELF PT_LOAD loader is required.\n");
        return 0;
    }
    return 1;
}
static void usage(const char *name){
    fprintf(stderr,
       "Usage: %s --raw BE32.bin [--rom genuine_128k.bin] [--start ADDR] "
       "[--cycles COUNT] [--fetch-wait CLOCKS] [--data-wait CLOCKS]\n"
       "Explicit host-start test runner; NO synthetic RISC boot firmware. "
       "Wait states are synthetic test values, NOT hardware measurements.\n",name);
}
int main(int argc,char **argv){
    uint8_t *ram=NULL,*rom=NULL;
    const char *input=NULL,*rom_name=NULL;
    rdv_device d;waits wait={0,0};
    uint32_t start=0,cycles=100,option;
    uint64_t step;
    rdv_result rc=RDV_OK;
    int i,result=1;
    for(i=1;i<argc;i++){
        if(!strcmp(argv[i],"--help")){usage(argv[0]);return 0;}
        if(i+1==argc){usage(argv[0]);return 2;}
        if(!strcmp(argv[i],"--raw"))input=argv[++i];
        else if(!strcmp(argv[i],"--rom"))rom_name=argv[++i];
        else if(!strcmp(argv[i],"--start") && number(argv[i+1],&option)){
            start=option;++i;
        }else if(!strcmp(argv[i],"--cycles") && number(argv[i+1],&option)){
            cycles=option;++i;
        }else if(!strcmp(argv[i],"--fetch-wait") && number(argv[i+1],&option)){
            wait.fetch=option;++i;
        }else if(!strcmp(argv[i],"--data-wait") && number(argv[i+1],&option)){
            wait.data=option;++i;
        }else{usage(argv[0]);return 2;}
    }
    if(!input){usage(argv[0]);return 2;}
    ram=(uint8_t*)calloc(RDV_LOCAL_MAX,1u);
    if(!ram){fprintf(stderr,"No memory\n");return 1;}
    if(!load_file(input,ram,RDV_LOCAL_MAX,0))goto done;
    if(rom_name){
        rom=(uint8_t*)malloc(RDV_ROM_BYTES);
        if(!rom || !load_file(rom_name,rom,RDV_ROM_BYTES,1))goto done;
    }
    rdv_device_init(&d,RDV_CHIP_V2200,ram,RDV_LOCAL_MAX,rom,
                    rom?RDV_ROM_BYTES:0u);
    if(wait.fetch>1000000u || wait.data>1000000u){
        fprintf(stderr,"Wait latency too high\n");goto done;
    }
    rdv_risc_bind_timing(&d.risc,&wait,inject);
    rdv_risc_host_start(&d.risc,start);
    puts("cycle,issued,retired,stalls,F,D,X1,X2,W,fetch_pending,fetch_ready,x2_ready,delay_slot_pending,fetch_wait,data_wait,vector_mul_hold,status");
    for(step=0;step<cycles;step++){
        const rdv_risc *r=&d.risc;
        uint32_t pc[RDV_PIPELINE_DEPTH];unsigned k;
        rc=rdv_risc_tick(&d.risc);
        for(k=0;k<RDV_PIPELINE_DEPTH;k++)
            pc[k]=r->stage[k].valid?r->stage[k].pc:UINT32_MAX;
        printf("%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64
               ",%08" PRIx32 ",%08" PRIx32 ",%08" PRIx32
               ",%08" PRIx32 ",%08" PRIx32 ",%u,%" PRIu64
               ",%" PRIu64 ",%u,%" PRIu64 ",%" PRIu64
               ",%" PRIu64 ",%d\n",
               r->cycles,r->issued,r->retired,r->stalls,
               pc[RDV_F],pc[RDV_D],pc[RDV_X1],pc[RDV_X2],pc[RDV_W],
               r->fetch_request_active?1u:0u,r->fetch_ready_cycle,
               r->stage[RDV_X2].memory_ready_cycle,
               r->delay_slot_pending?1u:0u,
               r->timing_counters.fetch_wait_cycles,
               r->timing_counters.data_wait_cycles,
               r->timing_counters.vector_multiply_hold_cycles,(int)rc);
        if(rc==RDV_HALT){result=0;break;}
        if(rc==RDV_OK || rc==RDV_STALL_MEMORY || rc==RDV_STALL_INPUT ||
           rc==RDV_STALL_OUTPUT || rc==RDV_STALL_DEPENDENCY)continue;
        fprintf(stderr,"RISC fault %d at PC=%08" PRIx32 " IR=%08" PRIx32 "\n",
                rc,r->fault_pc,r->fault_ir);
        break;
    }
    if(result==1 && !d.risc.faulted)
        fprintf(stderr,"Cycle limit reached without halt\n");
done:
    free(rom);free(ram);
    return result;
}
