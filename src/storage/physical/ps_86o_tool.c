/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ps_86o.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

static int inspect(const char *path,int verify)
{
    ps_86o *o=ps_86o_open(path);
    if(!o) return 0;
    printf("86O %s   %" PRIu32 " sectors   %u track(s)\n",
           ps_86o_kind(o)==PS_CD ? "CD" : "DVD",ps_86o_sectors(o),ps_86o_tracks(o));
    for(unsigned i=0;i<ps_86o_tracks(o);i++) {
        ps_86o_track t;
        if(!ps_86o_track_get(o,i,&t)) { ps_86o_close(o); return 0; }
        printf("Session %" PRIu32 " track %02" PRIu32 "   %s   LBA %" PRIu32
               "   sectors %" PRIu32 "   bytes %" PRIu32 "   pregap %" PRIu32 "\n",
               t.session,t.number,t.control&4 ? "data" : "audio",t.first_lba,
               t.sectors,t.sector_size,t.pregap);
    }
    int ok=!verify || ps_86o_verify(o);
    if(verify && ok) puts("Verified all frames and transition overrides.");
    ps_86o_close(o);
    return ok;
}

static int run(int argc,char **argv)
{
    int ok;
    if(argc==5 && !strcmp(argv[1],"pack") && (!strcmp(argv[2],"cd") || !strcmp(argv[2],"dvd")))
        ok=ps_86o_pack_iso(argv[3],argv[4],!strcmp(argv[2],"cd") ? PS_CD : PS_DVD);
    else if(argc==4 && !strcmp(argv[1],"unpack"))
        ok=ps_86o_unpack_iso(argv[2],argv[3]);
    else if(argc==3 && (!strcmp(argv[1],"inspect") || !strcmp(argv[1],"verify")))
        ok=inspect(argv[2],!strcmp(argv[1],"verify"));
    else {
        fputs("ps_86o pack cd|dvd input.iso NEW.86o\n"
              "ps_86o inspect image.86o\nps_86o verify image.86o\n"
              "ps_86o unpack image.86o NEW.iso\n"
              "ISO operations use a single track of 2048-byte sectors.\n"
              "Unpacking exports only nominal data and drops physical metadata.\n",stderr);
        return 2;
    }
    if(!ok) fputs("86O operation failed. Check input, free space and output path. "
                  "Output files must be new. Discard incomplete outputs.\n",stderr);
    return ok ? 0 : 1;
}

#ifdef _WIN32
int wmain(int argc,wchar_t **args)
{
    if(argc>5) return 2;
    char *utf8[5]={0};
    int rc=2;
    for(int i=1;i<argc;i++) {
        int n=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,args[i],-1,NULL,0,NULL,NULL);
        if(!n || !(utf8[i]=malloc(n)) ||
           !WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,args[i],-1,utf8[i],n,NULL,NULL))
            goto done;
    }
    rc=run(argc,utf8);
done:
    for(int i=1;i<argc;i++) free(utf8[i]);
    return rc;
}
#else
int main(int argc,char **argv) { return run(argc,argv); }
#endif
