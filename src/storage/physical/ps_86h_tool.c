/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ps_86h.h"
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
static int run(int argc,char **argv){
    int verify=argc==3&&!strcmp(argv[1],"verify");
    int pack=(argc==4||argc==5)&&!strcmp(argv[1],"pack");
    int unpack=(argc==4||argc==5)&&!strcmp(argv[1],"unpack");
    if((!verify&&!pack&&!unpack)||(pack&&!h_path(argv[3]))||(!pack&&!h_path(argv[2]))||
       (unpack&&h_path(argv[3]))){
        fprintf(stderr,"ps_86h pack disk.img.psflux NEW.86h [disk.img]\n"
                       "ps_86h verify disk.86h\nps_86h unpack disk.86h NEW.psflux [NEW.img]\n"
                       "ps_86h pack disk.86h MERGED.86h\nStop the VM first. Outputs must be new files.\n");
        return 2;
    }
    sqlite3 *db=NULL,*dest=NULL;
    ps_h *h=NULL;
    FILE *f=NULL,*img=NULL;
    int ok=0;
    if(!h_open(argv[2],SQLITE_OPEN_READONLY,&db,&h)||
       sqlite3_exec(db,"PRAGMA trusted_schema=OFF;BEGIN",NULL,NULL,NULL)!=SQLITE_OK)goto done;
    sqlite3_limit(db,SQLITE_LIMIT_LENGTH,4*1024*1024);
    if(h_legacy(h))fprintf(stderr,"Including the matching legacy .delta. Pack to a new .86h before writable use.\n");
    if(h_incomplete(h))fprintf(stderr,"Interrupted last transaction. Using the last complete commit.\n");
    if(verify){ok=h_verify(h,db);goto done;}
    if(pack){
        char *d=sqlite3_mprintf("%s.delta",argv[3]);
        if(!d)goto done;
        FILE *old=h_file(d,"rb");sqlite3_free(d);
        if(old){fclose(old);goto done;}
    }
    if(argc==5&&!(img=h_file(argv[4],pack?"rb":"wbx")))goto done;
    if(!(f=h_file(argv[3],"wbx")))goto done;
    if(pack){
        ok=h_export(f,db,h,img);
        if(fclose(f))ok=0;
        f=NULL;
        if(ok){
            sqlite3 *test=NULL;ps_h *copy=NULL;
            ok=h_open(argv[3],SQLITE_OPEN_READONLY,&test,&copy)&&h_verify(copy,test);
            h_close(copy);sqlite3_close(test);
        }
    }else{
        fclose(f);f=NULL;
        if(sqlite3_open_v2(argv[3],&dest,SQLITE_OPEN_READWRITE,NULL)!=SQLITE_OK)goto done;
        ok=h_restore(h,db,dest,img);
    }
done:
    if(f)fclose(f);
    if(img&&fclose(img))ok=0;
    if(!ok)fprintf(stderr,"86H operation failed. Check input, geometry, free space and output names. Discard incomplete new outputs.\n");
    sqlite3_close(dest);h_close(h);sqlite3_close(db);
    return ok?0:1;
}
#ifdef _WIN32
int wmain(int argc,wchar_t **args){
    if(argc>5)return 2;
    char *utf8[5]={0};int rc=2;
    for(int i=1;i<argc;i++){
        int n=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,args[i],-1,NULL,0,NULL,NULL);
        if(!n||!(utf8[i]=malloc(n))||
           !WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,args[i],-1,utf8[i],n,NULL,NULL))goto end;
    }
    rc=run(argc,utf8);
end:
    for(int i=1;i<argc;i++)free(utf8[i]);
    return rc;
}
#else
int main(int argc,char **argv){return run(argc,argv);}
#endif
