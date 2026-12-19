/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "physical_storage.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr,"SCSI check failed at %d: %s\n",__LINE__,#x); exit(1); } } while(0)

static void load(const char *path,uint8_t *bytes,size_t size)
{
    FILE *f=fopen(path,"rb");
    CHECK(f && fread(bytes,1,size,f)==size && fgetc(f)==EOF && !ferror(f));
    fclose(f);
}

static void exercise(const char *model,unsigned mode,double earliest,double latest,char **images)
{
    ps_config c;
    CHECK(ps_defaults(&c,PS_HDD,48000));
    c.fidelity=mode;
    ps_drive *d=ps_scsi_create(&c,model);
    CHECK(d);
    if (images) {
        uint8_t rom[4096],overlay[8192];
        load(images[0],rom,sizeof(rom));
        load(images[1],overlay,sizeof(overlay));
        overlay[0]^=1;
        CHECK(!ps_scsi_load(d,rom,sizeof(rom),overlay,sizeof(overlay)));
        overlay[0]^=1;
        CHECK(ps_scsi_load(d,rom,sizeof(rom),overlay,sizeof(overlay)));
    }
    if (c.kind==PS_HDD) CHECK(ps_set_travel(d,4096,800,15000));
    CHECK(ps_access(d,0,PS_READ,1));
    float buf[480];
    ps_state state;
    ps_scsi_state sc;
    double peak=0;
    unsigned n=0;
    do {
        CHECK(!ps_hdd_lines(d));
        ps_render(d,buf,480);
        for (unsigned i=0;i<480;i++) {
            CHECK(buf[i]>-2 && buf[i]<2);
            if (buf[i]>peak) peak=buf[i];
        }
        CHECK(ps_get_scsi(d,&sc) && !sc.fault);
        CHECK(ps_get_state(d,&state));
        CHECK(++n<=latest*100);
        if (sc.phase!=PS_SCSI_READY) CHECK(!state.read_gate);
    } while (sc.phase!=PS_SCSI_READY);
    CHECK(n>=earliest*100 && peak>.0001);
    CHECK(ps_hdd_lines(d)&PS_HDD_READY);
    if (!strcmp(model,"ST39103LW")) {
        /* Table 2, command overhead included but no rotational wait. */
        for (unsigned gate=PS_READ;gate<=PS_WRITE;gate++) {
            double single=ps_seek_time_us(d,1./9800,gate);
            double full=ps_seek_time_us(d,1,gate);
            double expected=gate==PS_WRITE ? 900 : 700;
            CHECK(single>expected-90 && single<expected+90);
            expected=gate==PS_WRITE ? 13200 : 12200;
            CHECK(full>expected-200 && full<expected+200);
            double sector0=ps_scsi_sector_us(d,1,gate,0,300);
            double sector150=ps_scsi_sector_us(d,1,gate,150,300);
            CHECK(sector0>=full && sector0<full+6100);
            double delta=sector0>sector150 ? sector0-sector150 : sector150-sector0;
            CHECK(delta>2950 && delta<3050);
            printf("18LP gate %u single %.3f ms full %.3f ms\n",gate,single*.001,full*.001);
        }
    }
    if (images) CHECK(sc.firmware && sc.overlay && sc.pulses==1070 && sc.pc==0x41a7);
    printf("%s %s %.2fs pulses %u, peak %.4f\n",model,mode ? "detailed":"realtime",n*.01,sc.pulses,peak);
    double seek=ps_seek_time_us(d,.85,PS_READ);
    CHECK(seek>0 && seek<300000);
    ps_scsi_state after;
    CHECK(ps_get_scsi(d,&after) && sc.cycles==after.cycles && sc.pulses==after.pulses);
    CHECK(ps_access(d,.85,PS_READ,1));
    ps_render(d,buf,480);
    ps_drive *copy=ps_drive_clone(d);
    CHECK(copy);
    for (unsigned i=0;i<30;i++) {
        float other[480];
        ps_render(d,buf,480);
        ps_render(copy,other,480);
        CHECK(!memcmp(buf,other,sizeof(buf)));
    }
    ps_destroy(copy);
    CHECK(ps_hdd_lines(d)&PS_HDD_SEEK_COMPLETE);
    CHECK(ps_get_state(d,&state) && state.read_gate);
    if (images) CHECK(ps_get_scsi(d,&after) && after.pulses>sc.pulses && !after.fault);
    CHECK(ps_access(d,.85,PS_IDLE,0));
    ps_render(d,buf,480);
    CHECK(ps_get_scsi(d,&sc) && sc.phase==PS_SCSI_STOPPED && !ps_hdd_lines(d));
    CHECK(ps_access(d,0,PS_IDLE,1));
    ps_render(d,buf,480);
    CHECK(ps_get_scsi(d,&sc) && sc.phase!=PS_SCSI_READY);
    ps_reset(d);
    CHECK(ps_get_scsi(d,&sc) && sc.phase==PS_SCSI_STOPPED && sc.firmware==!!images);
    ps_destroy(d);
}

static void check_images(const uint8_t *image)
{
    const char *names[]={"ST39103LW","ST39103LWV","ST318203LW","ST318203LWV",
                         "ST39133LWV","ST318233LWV","DPES31080","ST225N","unknown"};
    for (unsigned i=0;i<sizeof(names)/sizeof(*names);i++) {
        ps_config c;
        uint32_t size;
        CHECK(ps_defaults(&c,PS_HDD,48000));
        ps_drive *d=ps_scsi_create(&c,names[i]);
        CHECK(d);
        const char *file=ps_scsi_load_file(d,&size);
        if (i<4) {
            CHECK(file && !strcmp(file,"b227.lod") && size==0x43400);
            if (image) CHECK(ps_scsi_load(d,image+0x3400,0x40000,image+0x200,0x3000));
        } else {
            CHECK(!file && !size);
            if (image) CHECK(!ps_scsi_load(d,image,0x43400,NULL,0));
        }
        ps_destroy(d);
    }
}

static void cheetah(const char *file,const char *model,unsigned mode)
{
    static uint8_t image[0x43400];
    load(file,image,sizeof image);
    check_images(image);
    ps_config c;
    CHECK(ps_defaults(&c,PS_HDD,48000));
    c.fidelity=mode;
    ps_drive *d=ps_scsi_create(&c,model);
    CHECK(d && ps_set_travel(d,9801,700,12200));
    CHECK(!ps_scsi_load(d,image,sizeof image-1,NULL,0));
    image[0]^=1;
    CHECK(!ps_scsi_load(d,image,sizeof image,NULL,0));
    image[0]^=1;
    image[0x3400]^=1;
    CHECK(!ps_scsi_load(d,image+0x3400,0x40000,image+0x200,0x3000));
    image[0x3400]^=1;
    CHECK(ps_scsi_load(d,image,sizeof image,NULL,0));
    CHECK(!ps_scsi_load(d,image,sizeof image,NULL,0));
    memset(image,0,sizeof image); /* Board owns its ROM. */
    CHECK(ps_access(d,0,PS_IDLE,1));
    ps_scsi_state sc;
    ps_state state;
    unsigned motor=0,seek=0,n=0;
    float buf[48],other[48];
    do {
        CHECK(!ps_hdd_lines(d));
        ps_render(d,buf,48);
        CHECK(ps_get_state(d,&state) && ps_get_scsi(d,&sc));
        CHECK(!sc.fault && sc.firmware==PS_SCSI_C166 && sc.cycles);
        CHECK(++n<32000);
        if (n==250) {
            ps_drive *copy=ps_drive_clone(d);
            CHECK(copy);
            ps_render(copy,other,48);
            ps_scsi_state after;
            CHECK(ps_get_scsi(d,&after) && sc.cycles==after.cycles);
            ps_render(d,buf,48);
            CHECK(!memcmp(buf,other,sizeof buf));
            ps_destroy(copy);
            n++;
        }
        uint32_t signals=ps_scsi_signals(d);
        if (!motor && (signals&PS_SCSI_MOTOR)) motor=n;
        if (!motor) CHECK(state.rpm==0);
        if (!seek && (signals&PS_SCSI_POSITION)) {
            CHECK(motor && state.rpm>9800);
            seek=n;
        }
        CHECK(!state.read_gate && !state.write_gate);
    } while (sc.phase!=PS_SCSI_READY);
    printf("%s startup motor %u ms, service seek %u ms, ready %u ms\n",model,motor,seek,n);
    CHECK(motor>500 && motor<1300 && seek>motor && n>seek && state.rpm>9900);
    for (unsigned gate=PS_READ;gate<=PS_WRITE;gate++) {
        unsigned track=gate==PS_WRITE ? 500 : 9278;
        double pos=track/9800.0;
        CHECK(ps_get_scsi(d,&sc));
        double us=ps_seek_time_us(d,pos,gate);
        ps_scsi_state after;
        CHECK(us>0 && us<30000 && ps_get_scsi(d,&after) && sc.cycles==after.cycles);
        CHECK(ps_access(d,pos,gate,1));
        ps_render(d,buf,1);
        CHECK(ps_scsi_signals(d)&PS_SCSI_HOST_SEEK);
        CHECK(ps_scsi_last_seek(d)==((gate==PS_WRITE ? 0x250000u : 0x150000u)|track));
        CHECK(!(ps_hdd_lines(d)&PS_HDD_SEEK_COMPLETE));
        unsigned t=1;
        while (!(ps_hdd_lines(d)&PS_HDD_SEEK_COMPLETE)) {
            ps_render(d,buf,1);
            CHECK(++t<1440);
        }
        CHECK(us==t*1e6/c.sample_rate);
        CHECK(ps_get_state(d,&state));
        CHECK(gate==PS_WRITE ? state.write_gate : state.read_gate);
    }
    CHECK(ps_access(d,0,PS_IDLE,0));
    ps_render(d,NULL,48);
    CHECK(!ps_scsi_signals(d) && !ps_hdd_lines(d));
    CHECK(ps_access(d,0,PS_IDLE,1));
    ps_render(d,NULL,48);
    CHECK(ps_get_scsi(d,&sc) && sc.phase==PS_SCSI_SPINUP && sc.cycles<30000);
    ps_reset(d);
    CHECK(ps_get_scsi(d,&sc) && sc.phase==PS_SCSI_STOPPED && sc.firmware==PS_SCSI_C166);
    ps_destroy(d);
}

int main(int argc,char **argv)
{
    if (argc==2) {
        cheetah(argv[1],"ST39103LW",PS_REALTIME);
        cheetah(argv[1],"ST318203LWV",PS_DETAILED);
        return 0;
    }
    if (argc==3) {
        exercise("ST225N",PS_REALTIME,10,16,argv+1);
        exercise("ST225N",PS_DETAILED,10,16,argv+1);
        return 0;
    }
    CHECK(argc==1);
    check_images(NULL);
    /* A fixed power-on timer would incorrectly grant access here. */
    ps_config c;
    CHECK(ps_defaults(&c,PS_HDD,48000));
    ps_drive *d=ps_scsi_create(&c,"XC09L011");
    ps_command cmd={c.nominal_rpm,c.outer_mm,PS_READ,PS_FAULT_STALL};
    CHECK(d && ps_command_set(d,&cmd));
    ps_render(d,NULL,5*48000);
    CHECK(!ps_hdd_lines(d));
    cmd.faults=PS_FAULT_TRACKING;
    CHECK(ps_command_set(d,&cmd));
    ps_render(d,NULL,5*48000);
    CHECK(!ps_hdd_lines(d));
    cmd.faults=0;
    CHECK(ps_command_set(d,&cmd));
    ps_render(d,NULL,2*48000);
    CHECK(ps_hdd_lines(d)&PS_HDD_READY);
    ps_destroy(d);
    exercise("ST225N",PS_REALTIME,9,16,NULL);
    exercise("DPES30540",PS_REALTIME,9.5,10.5,NULL);
    exercise("DPES31080",PS_REALTIME,11.5,12.5,NULL);
    exercise("ST39103LW",PS_REALTIME,11,15,NULL);
    exercise("ST318203LW",PS_REALTIME,21,28,NULL);
    exercise("XC09L011",PS_DETAILED,2,10,NULL);
    exercise("D3856",PS_REALTIME,2,12,NULL);
    return 0;
}
