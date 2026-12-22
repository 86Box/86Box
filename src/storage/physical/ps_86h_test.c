/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ps_86h.h"
#include "ps_hcodec.h"
#include "physical_st412.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>
#define CHECK(x) do{if(!(x)){fprintf(stderr,"%s failed at %d\n",#x,__LINE__);exit(1);}}while(0)
static uint32_t rng=72;
static uint32_t next_word(void){
    rng^=rng<<13;rng^=rng>>17;rng^=rng<<5;return rng;
}
static void bad_media(void){
    unsigned n=14000;
    ps_domain *v=calloc(n,sizeof *v),*test=calloc(n,sizeof *test);
    unsigned char *buf=malloc(H_RAW_MAX);CHECK(buf&&v&&test);
    for(unsigned i=0;i<n;i++){
        v[i]=(ps_domain){i*(PS_TURN/n)+next_word(),(int16_t)next_word(),(uint16_t)next_word(),next_word()};
        if(i%11==0)v[i].level=0;
        if(i%17==0)v[i].level=-32768;
    }
    for(int k=0;k<3;k++){
        unsigned len=h_encode((h_params){k,k==1?17:26,33,900},v,n,buf);
        CHECK(len&&h_decode(buf,len,test,n));
        for(unsigned j=0;j<n;j++)CHECK(v[j].at==test[j].at&&v[j].level==test[j].level&&
            v[j].width==test[j].width&&v[j].born==test[j].born);
        CHECK(!h_decode(buf,len-1,test,n));
    }
    free(buf);free(v);free(test);
}
static uint8_t bytes[8*26*512];
#include "ps_recovery_test.h"
static int load(void *user,uint32_t first,unsigned n,uint8_t *data){
    (void)user;
    if(first+n>8*26)return 0;
    memcpy(data,bytes+first*512,n*512);return 1;
}
static void access_sector(ps_medium *m,ps_port *p,int write,unsigned lba,unsigned spt){
    ps_pass pass;ps_transfer report;uint8_t buf[512]={0};
    CHECK(ps_media_pass(m,&pass,NULL,lba/spt/4));
    if(write){
        for(int j=0;j<512;j++)buf[j]=(uint8_t)next_word();
        memcpy(bytes+lba*512,buf,512);
    }
    ps_port_attempt(p,0);
    CHECK(ps_port_wait(p,lba,(double)(lba%spt)/spt,3600,0)>=0);
    CHECK(ps_port_sector(p,lba,buf,write,&pass,&report));
    CHECK(!memcmp(bytes+512*lba,buf,512));
}
static void exercise(unsigned fmt){
    char old[96],base[96],delta[110],fold[96];
    unsigned spt=fmt==PS_MFM?17:26;
    unsigned stamp=(unsigned)time(NULL)^next_word();
    snprintf(old,sizeof old,"h-test-%u.86d",stamp);
    snprintf(base,sizeof base,"h-test-%u.86h",stamp);
    snprintf(fold,sizeof fold,"h-fold-%u.86h",stamp);
    snprintf(delta,sizeof delta,"%s.delta",base);
    FILE *f=fopen(old,"wbx");CHECK(f);fclose(f);
    for(unsigned j=0;j<sizeof bytes;j++)bytes[j]=next_word();
    ps_config c;CHECK(ps_profile_config(&c,"seagate-st225",48000));
    ps_medium *m=ps_media_create(&c,fmt,4,spt,8);
    CHECK(m&&ps_media_attach(m,old,2,PS_STORE_BACKED|PS_STORE_MANUAL));
    ps_port *port=ps_port_open(m,old,2,0,load,NULL);CHECK(port);
    for(unsigned i=0;i<spt*6;i++)access_sector(m,port,1,i,spt);
    CHECK(ps_media_damage(m,1,16,2,.02));
    CHECK(ps_platter_scar(ps_port_platter(port),0,1,1,2,PS_TURN/3,500,.21));
    ps_port_close(port);ps_media_destroy(m);
    sqlite3 *db=NULL;ps_h *h=NULL;
    CHECK(h_open(old,SQLITE_OPEN_READONLY,&db,&h));
    FILE *img=tmpfile();CHECK(img&&fwrite(bytes,512,8*spt,img)==8*spt);
    FILE *out=fopen(base,"wbx");CHECK(out&&h_export(out,db,h,img));
    fseek(out,0,SEEK_END);long size=ftell(out);
    fclose(out);fclose(img);sqlite3_close(db);h_close(h);h=NULL;
    f=fopen(old,"rb");CHECK(f);fseek(f,0,SEEK_END);
    printf("%s random payloads, sparse tracks: %ld 86D bytes, %ld 86H incl. image\n",
           fmt==PS_MFM?"MFM":"RLL",ftell(f),size);fclose(f);
    for(int stage=0;stage<3;stage++){
        const char *path=stage==2?fold:base;
        m=ps_media_reopen(path,stage!=0);CHECK(m);
        port=ps_port_open(m,path,2,stage!=0,NULL,NULL);CHECK(port);
        for(unsigned i=0;i<spt*8;i++)access_sector(m,port,0,i,spt);
        if(!stage){
            access_sector(m,port,1,5,spt);access_sector(m,port,1,7*spt+1,spt);
            CHECK(ps_media_age(m,.25));
            CHECK(ps_media_damage(m,1,0,0,0));
            CHECK(ps_media_damage(m,3,7,3,.1));
            CHECK(ps_platter_scar(ps_port_platter(port),0,1,0,0,33,1,.05));
        }else CHECK(ps_media_elapsed(m)==.25);
        ps_port_close(port);ps_media_destroy(m);
        if(stage==1){
            db=NULL;h=NULL;CHECK(h_open(base,SQLITE_OPEN_READONLY,&db,&h)&&h_verify(h,db));
            out=fopen(fold,"wbx");CHECK(out&&h_export(out,db,h,NULL));
            fclose(out);h_close(h);sqlite3_close(db);
        }
    }
    db=NULL;h=NULL;CHECK(h_open(fold,SQLITE_OPEN_READONLY,&db,&h));
    sqlite3_stmt *meta=NULL;
    CHECK(sqlite3_prepare_v2(db,"SELECT (SELECT count(*) FROM ring_scars), (SELECT sum(lba) FROM coating)",-1,&meta,NULL)==SQLITE_OK);
    CHECK(sqlite3_step(meta)==SQLITE_ROW&&sqlite3_column_int(meta,0)==2&&sqlite3_column_int(meta,1)==3);
    sqlite3_finalize(meta);
    uint8_t track[26*512];
    for(int i=0;i<8;i++)CHECK(h_import(h,i,spt,track)&&!memcmp(track,bytes+i*spt*512,spt*512));
    h_close(h);sqlite3_close(db);
    CHECK(file_size(base)>size);
    recovery(base,stamp);
    CHECK(!fopen(delta,"rb"));
    CHECK(!remove(old)&&!remove(base)&&!remove(fold));
}
int main(void){bad_media();exercise(PS_MFM);exercise(PS_RLL27);return 0;}
