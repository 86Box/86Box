/* SPDX-License-Identifier: GPL-2.0-or-later */
static long file_size(const char *path){
    FILE *f=fopen(path,"rb");CHECK(f&&!fseek(f,0,SEEK_END));
    long n=ftell(f);CHECK(!fclose(f));return n;
}
static void recovery(const char *base,unsigned stamp){
    char name[96];
    snprintf(name,sizeof name,"h-torn-%u.86h",stamp);
    long prior=file_size(base);
    ps_medium *m=ps_media_reopen(base,0);CHECK(m);
    CHECK(!ps_media_reopen(base,0)); /* no second writer */
    CHECK(ps_media_age(m,.5));ps_media_destroy(m);
    long full=file_size(base);CHECK(full>prior+48);
    unsigned char *data=malloc(full);CHECK(data);
    FILE *f=fopen(base,"rb");CHECK(f&&fread(data,1,full,f)==(size_t)full);fclose(f);
    CHECK(!memcmp(data+prior,"86HJ",4)&&!memcmp(data+full-12,"86HC",4));
    long cuts[]={1,25,39,full-prior-1,full-prior};
    for(unsigned i=0;i<5;i++){
        if(i==4)data[full-15]^=1;
        size_t len=prior+cuts[i];
        f=fopen(name,"wbx");CHECK(f&&fwrite(data,1,len,f)==len&&!fclose(f));
        m=ps_media_reopen(name,1);
        if(i==4)CHECK(!m); /* a complete damaged frame is not an interrupted tail */
        else{
            CHECK(m&&ps_media_elapsed(m)==.25);ps_media_destroy(m);
            CHECK(file_size(name)==(long)len);
            m=ps_media_reopen(name,0);
            CHECK(m&&ps_media_age(m,.125));ps_media_destroy(m);
            m=ps_media_reopen(name,1);CHECK(m&&ps_media_elapsed(m)==.375);ps_media_destroy(m);
        }
        CHECK(!remove(name));
    }
    free(data);
}
