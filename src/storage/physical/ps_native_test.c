/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "physical_st412.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#define CHECK(x) do{if(!(x)){fprintf(stderr,"%s failed at %d\n",#x,__LINE__);exit(1);}}while(0)
#include "ps_recovery_test.h"

static int imports;
static int count_import(void *user,uint32_t first,unsigned count,uint8_t *buffer)
{
    (void)user;(void)first;
    imports++;
    memset(buffer,0,count*512);
    return 1;
}

/* A blank backed disk must not start importing the host image on reopen. */
static void blank_origin(const char *path,const ps_config *c)
{
    ps_medium *m=ps_media_create(c,PS_MFM,4,17,2);
    CHECK(m&&ps_media_attach(m,path,2,PS_STORE_BACKED|PS_STORE_BLANK));
    ps_media_destroy(m);
    m=ps_media_reopen(path,0);
    CHECK(m);
    ps_port *port=ps_port_open(m,path,2,0,count_import,NULL);
    CHECK(port);
    ps_pass pass;
    ps_transfer tr;
    uint8_t bytes[512];
    CHECK(ps_media_pass(m,&pass,NULL,.5));
    CHECK(!ps_port_sector(port,0,bytes,0,&pass,&tr)&&tr.code==0x10);
    CHECK(!imports);
    ps_port_close(port);ps_media_destroy(m);
    CHECK(!remove(path));
}

int main(void)
{
    char path[128],delta[144];
    unsigned stamp=(unsigned)time(NULL)^(unsigned)clock();
    snprintf(path,sizeof path,"native-%u.86d",stamp);
    snprintf(delta,sizeof delta,"%s.delta",path);
    ps_config c;
    CHECK(ps_profile_config(&c,"seagate-st225",48000));
    ps_medium *m=ps_media_create(&c,PS_MFM,4,17,2);
    CHECK(m&&ps_media_attach(m,path,2,PS_STORE_MANUAL));
    CHECK(ps_media_age(m,.25));
    ps_media_destroy(m);
    FILE *f=fopen(path,"rb");
    char magic[4];
    CHECK(f&&fread(magic,1,4,f)==4&&!memcmp(magic,"86BH",4)&&!fclose(f));
    recovery(path,stamp);
    f=fopen(delta,"wbx");CHECK(f&&!fclose(f));
    CHECK(!ps_media_reopen(path,0)&&!ps_media_reopen(path,1));
    CHECK(!remove(delta)&&!remove(path));
    blank_origin(path,&c);
    /* Never initialize a legacy or unknown recording as a new image. */
    f=fopen(path,"wbx");
    const char old[]="SQLite format 3";
    CHECK(f&&fwrite(old,1,sizeof old,f)==sizeof old&&!fclose(f));
    m=ps_media_create(&c,PS_MFM,4,17,2);
    CHECK(m&&!ps_media_attach(m,path,2,PS_STORE_MANUAL));
    ps_media_destroy(m);
    CHECK(file_size(path)==sizeof old&&!remove(path));
    return 0;
}
