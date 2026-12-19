/* SPDX-License-Identifier: GPL-2.0-or-later
 * Offline manipulation of a simulator sidecar. Never opens a disk image.
 */
#include "physical_media.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

static int number(const char *text,double *out)
{
    char *end=NULL;
    double n=strtod(text,&end);
    if(!end||end==text||*end||!isfinite(n)||n<0)return 0;
    *out=n;return 1;
}

int main(int argc,char **argv)
{
    double lba=0,years=0,cell=0,width=0,depth=0;
    int info=argc==3&&!strcmp(argv[2],"info");
    int age=argc==4&&!strcmp(argv[2],"age")&&number(argv[3],&years)&&years>0;
    int patch=argc==7&&!strcmp(argv[2],"damage")&&number(argv[4],&cell)&&
              number(argv[5],&width)&&width>0&&number(argv[6],&depth)&&depth>0&&depth<=1;
    int clear=argc==4&&!strcmp(argv[2],"clear");
    if((!info&&!age&&!patch&&!clear)||((patch||clear)&&(!number(argv[3],&lba)||
        lba>UINT32_MAX||(uint32_t)lba!=lba))){
        fprintf(stderr,"Close the VM first. Usage with an existing .psflux file\n"
                       "  ps_retention FILE info\n  ps_retention FILE age YEARS\n"
                       "  ps_retention FILE damage LBA CENTER_CELL WIDTH_CELLS DEPTH_0_TO_1\n"
                       "  ps_retention FILE clear LBA\n");
        return 2;
    }
    ps_medium *m=ps_media_reopen(argv[1],info);
    if(!m){fprintf(stderr,"Cannot open the magnetic sidecar.\n");return 1;}
    int ok=info||(age?ps_media_age(m,years):ps_media_damage(m,(uint32_t)lba,cell,width,depth));
    if(!ok)fprintf(stderr,"Change rejected.\n");
    else if(age||info)printf("Elapsed medium time %.9f years\n",ps_media_elapsed(m));
    else printf("Coating patch %s on sector %u\n",clear?"cleared":"recorded",(uint32_t)lba);
    ps_media_destroy(m);return !ok;
}
