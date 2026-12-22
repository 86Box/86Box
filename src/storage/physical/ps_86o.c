/* SPDX-License-Identifier: GPL-2.0-or-later
 * Native 86O optical carrier. Independent indexed frames, nominal sectors
 * plus sparse physical deviations. See 86O.md for the on-disk contract. */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#define _FILE_OFFSET_BITS 64
#endif
#include "ps_86o.h"
#include "ps_optical_channel.h"
#include "ps_master.h"
#include "ps_native.h" /* h_file: same UTF-8 and exclusive creation as 86H */
#include "ps_tile.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zstd.h>
#ifdef _WIN32
#define fseeko _fseeki64
#define ftello _ftelli64
#endif

enum {
    HEADER=64, TRACK=28, ENTRY=24, GROUP=32, LIMIT=8388608,
    VERSION=1, CHANNEL=2, EXACT=65534, LITERAL=65535, MAX_MAP=PS_86O_CD_BITS/8,
    FRAME=GROUP*(4+PS_86O_MAX_BYTES+PS_86O_MAX_DEFECTS*12+4+MAX_MAP)
};

struct ps_86o {
    FILE *file;
    unsigned kind, count, frames, next, used, cached;
    uint32_t sectors;
    int writing, failed;
    unsigned channel;
    ps_projection projection;
    size_t master_bytes;
    void *master;
    /* Two decoded summaries are sufficient to span a group boundary.
     * The channel cache never retains pointers into the frame buffer. */
    uint32_t summary[2], modified[2];
    uint8_t *directory, *compressed;
    ps_86o_track track[PS_86O_MAX_TRACKS];
    /* Each sector points inside the single decoded frame. A sparse
     * override is reconstructed into a separate per-frame cache. */
    uint8_t raw[FRAME], map[GROUP][MAX_MAP];
    const uint8_t *slot[GROUP];
    unsigned size[GROUP];
};

static uint32_t get16(const uint8_t *p)
{
    return p[0] | ((uint32_t)p[1]<<8);
}
static uint32_t get32(const uint8_t *p)
{
    return get16(p) | (get16(p+2)<<16);
}
static uint64_t get64(const uint8_t *p)
{
    return get32(p) | ((uint64_t)get32(p+4)<<32);
}
static void put16(uint8_t *p,uint32_t v)
{
    p[0]=(uint8_t)v;
    p[1]=(uint8_t)(v>>8);
}
static void put32(uint8_t *p,uint32_t v)
{
    put16(p,v);
    put16(p+2,v>>16);
}
static void put64(uint8_t *p,uint64_t v)
{
    put32(p,(uint32_t)v);
    put32(p+4,(uint32_t)(v>>32));
}
static int geometry(ps_86o *o)
{
    if(!o->count || o->count>PS_86O_MAX_TRACKS || (o->kind!=PS_CD && o->kind!=PS_DVD))
        return 0;
    uint32_t next=0,session=0;
    for(unsigned i=0;i<o->count;i++) {
        const ps_86o_track *t=&o->track[i];
        if(t->number!=i+1 || !t->session || t->session<session || t->session>session+1 ||
           t->control>15 || t->first_lba!=next || !t->sectors || t->sectors>LIMIT-next ||
           t->pregap>LIMIT || (i && t->pregap>=o->track[i-1].sectors)) return 0;
        if(o->kind==PS_CD) {
            if(t->sector_size!=2352 && t->sector_size!=2448 &&
               !(t->sector_size==2048 && (t->control&4))) return 0;
        } else if(!(t->control&4) || (t->sector_size!=2048 && t->sector_size!=2366))
            return 0;
        next+=t->sectors;
        session=t->session;
    }
    o->sectors=next;
    o->frames=(next+GROUP-1)/GROUP;
    return 1;
}
static unsigned directory_size(const ps_86o *o)
{
    return o->count*TRACK+o->frames*ENTRY;
}
static int allocate(ps_86o *o)
{
    o->directory=calloc(1,directory_size(o));
    o->compressed=malloc(ZSTD_compressBound(FRAME));
    o->cached=UINT32_MAX;
    o->summary[0]=o->summary[1]=UINT32_MAX;
    return o->directory && o->compressed;
}
static uint8_t *entry(ps_86o *o,unsigned frame)
{
    return o->directory+o->count*TRACK+frame*ENTRY;
}
static unsigned track_at(const ps_86o *o,unsigned lba)
{
    unsigned lo=0,hi=o->count;
    while(lo+1<hi) {
        const unsigned mid=(lo+hi)/2;
        if(lba<o->track[mid].first_lba) hi=mid;
        else lo=mid;
    }
    return lo;
}
static unsigned bytes_at(const ps_86o *o,unsigned lba)
{
    return o->track[track_at(o,lba)].sector_size;
}
int ps_86o_nominal(ps_86o *o,uint32_t lba,const uint8_t *sector,unsigned bytes,
                   uint8_t *packed,unsigned capacity)
{
    if(!o || lba>=o->sectors || !packed || !sector) return 0;
    unsigned index=track_at(o,lba);
    if(bytes!=o->track[index].sector_size) return 0;
    /* INDEX 00 occupies the final sectors of the preceding storage
     * extent but the subcode clock counts down to the next INDEX 01. */
    if(index+1<o->count && o->track[index+1].first_lba-lba<=o->track[index+1].pregap)
        index++;
    const ps_86o_track *t=&o->track[index];
    int32_t relative=(int32_t)lba-(int32_t)t->first_lba;
    return ps_channel_encode_track(o->kind,lba,t->number,t->control,relative,
                                   sector,bytes,packed,capacity);
}
static unsigned cells(const ps_86o *o)
{
    return o->kind==PS_CD ? PS_86O_CD_BITS : PS_86O_DVD_BITS;
}
static int valid_defect(const ps_86o *o,unsigned first,unsigned count,unsigned reflection)
{
    return first<cells(o) && count && count<=cells(o)-first && reflection<=32768;
}

void ps_86o_close(ps_86o *o)
{
    if(!o) return;
    if(o->file) fclose(o->file);
    free(o->directory);
    free(o->master);
    free(o->compressed);
    free(o);
}
unsigned ps_86o_kind(ps_86o *o) { return o ? o->kind : PS_KIND_COUNT; }
unsigned ps_86o_tracks(ps_86o *o) { return o ? o->count : 0; }
uint32_t ps_86o_sectors(ps_86o *o) { return o ? o->sectors : 0; }
int ps_86o_track_get(ps_86o *o,unsigned index,ps_86o_track *track)
{
    if(!o || index>=o->count || !track) return 0;
    *track=o->track[index];
    return 1;
}

ps_86o *ps_86o_open(const char *path)
{
    if(!path || !*path) return NULL;
    ps_86o *o=calloc(1,sizeof *o);
    if(!o) return NULL;
    uint8_t header[HEADER];
    o->file=h_file(path,"rb");
    if(!o->file || fread(header,1,HEADER,o->file)!=HEADER || memcmp(header,"86OI",4) ||
       get32(header+4)!=VERSION || get32(header+20)!=GROUP ||
       (get32(header+32)!=1 && get32(header+32)!=CHANNEL) ||
       get32(header+60)!=ps_tile_digest(header,60)) goto fail;
    for(unsigned i=40;i<60;i++) if(header[i]) goto fail;
    const unsigned medium=get32(header+8);
    o->channel=get32(header+32);
    if(medium!=1 && medium!=2) goto fail;
    o->kind=medium==1 ? PS_CD : PS_DVD;
    o->count=get32(header+12);
    o->sectors=get32(header+16);
    if(!o->count || o->count>PS_86O_MAX_TRACKS || !o->sectors || o->sectors>LIMIT) goto fail;
    o->frames=(o->sectors+GROUP-1)/GROUP;
    const uint64_t end=get64(header+24);
    if(end>INT64_MAX || fseeko(o->file,0,SEEK_END) || ftello(o->file)!=(int64_t)end ||
       fseeko(o->file,HEADER,SEEK_SET) || !allocate(o)) goto fail;
    const unsigned n=directory_size(o);
    if(fread(o->directory,1,n,o->file)!=n || ps_tile_digest(o->directory,n)!=get32(header+36))
        goto fail;
    for(unsigned i=0;i<o->count;i++) {
        const uint8_t *p=o->directory+i*TRACK;
        o->track[i]=(ps_86o_track){get32(p),get32(p+4),get32(p+8),get32(p+12),
                                  get32(p+16),get32(p+20),get32(p+24)};
    }
    if(!geometry(o) || o->sectors!=get32(header+16)) goto fail;
    uint64_t offset=HEADER+n;
    for(unsigned f=0;f<o->frames;f++) {
        const uint8_t *p=entry(o,f);
        const unsigned stored=get32(p+8),raw=get32(p+12);
        if(get64(p)!=offset || !stored || stored>raw || raw>FRAME ||
           offset>end || stored>end-offset || get32(p+20)) goto fail;
        offset+=stored;
    }
    if(offset!=end) goto fail;
    return o;
fail:
    ps_86o_close(o);
    return NULL;
}

/* Reconstruct only overridden channel maps. The final checksum guards
 * against accidentally decoding an old patch with a changed encoder. */
static int restore_map(ps_86o *o,unsigned lba,const uint8_t *data,unsigned bytes,
                       const uint8_t *p,unsigned length)
{
    uint8_t *map=o->map[lba%GROUP];
    const unsigned bits=cells(o),size=bits/8;
    const uint32_t hash=get32(p);
    p+=4;
    if(length==LITERAL) memcpy(map,p,size);
    else {
        if(ps_86o_nominal(o,lba,data,bytes,map,size)!=(int)bits) return 0;
        if(length==EXACT) length=0;
        unsigned next=0;
        for(unsigned j=0;j<length;j++,p+=3) {
            const unsigned pos=get16(p);
            if(pos<next || pos>=size || !p[2]) return 0;
            map[pos]^=p[2];
            next=pos+1;
        }
    }
    return hash==ps_tile_digest(map,size);
}
static int decode_frame(ps_86o *o,unsigned f)
{
    const uint8_t *e=entry(o,f);
    const unsigned stored=get32(e+8),raw=get32(e+12);
    o->cached=UINT32_MAX;
    if(fseeko(o->file,(int64_t)get64(e),SEEK_SET)) return 0;
    if(stored==raw) {
        if(fread(o->raw,1,raw,o->file)!=raw) return 0;
    } else {
        if(fread(o->compressed,1,stored,o->file)!=stored ||
           ZSTD_findFrameCompressedSize(o->compressed,stored)!=stored ||
           ZSTD_decompress(o->raw,raw,o->compressed,stored)!=raw) return 0;
    }
    if(ps_tile_digest(o->raw,raw)!=get32(e+16)) return 0;
    const uint8_t *p=o->raw,*end=p+raw;
    uint32_t modified=0;
    for(unsigned i=0;i<GROUP && f*GROUP+i<o->sectors;i++) {
        const unsigned lba=f*GROUP+i,bytes=bytes_at(o,lba);
        if((size_t)(end-p)<4+bytes) return 0;
        o->slot[i]=p;
        o->size[i]=bytes;
        const unsigned count=get16(p),length=get16(p+2);
        if(count || length) modified|=UINT32_C(1)<<i;
        const uint8_t *data=p+4;
        p=data+bytes;
        if(count>PS_86O_MAX_DEFECTS || (size_t)(end-p)<count*12) return 0;
        for(unsigned j=0;j<count;j++,p+=12)
            if(!valid_defect(o,get32(p),get32(p+4),get16(p+10))) return 0;
        if(length) {
            const unsigned size=cells(o)/8;
            if(length<EXACT && length*3>=size) return 0;
            const unsigned needed=4+(length==LITERAL ? size : length==EXACT ? 0 : length*3);
            if((size_t)(end-p)<needed || !restore_map(o,lba,data,bytes,p,length)) return 0;
            p+=needed;
        }
    }
    if(p!=end) return 0;
    o->modified[f%2]=modified;
    o->summary[f%2]=f;
    o->cached=f;
    return 1;
}
static int locate(ps_86o *o,uint32_t lba)
{
    return o && !o->writing && lba<o->sectors &&
           (o->cached==lba/GROUP || decode_frame(o,lba/GROUP));
}
void *ps_master_cache(ps_86o *o,size_t bytes)
{
    if(!o || o->writing || !bytes || bytes>2u*1024*1024) return NULL;
    if(!o->master) {
        o->master=calloc(1,bytes);
        o->master_bytes=bytes;
    }
    return bytes==o->master_bytes ? o->master : NULL;
}

int ps_master_legacy(ps_86o *o) { return o && o->channel==1; }
ps_projection *ps_master_projection(ps_86o *o)
{
    return o && !o->writing ? &o->projection : NULL;
}

int ps_master_changed(ps_86o *o,uint32_t first,unsigned count)
{
    if(!o || o->writing) return -1;
    while(count && first<o->sectors) {
        unsigned f=first/GROUP, offset=first%GROUP;
        if(o->summary[f%2]!=f && !decode_frame(o,f)) return -1;
        unsigned n=GROUP-offset;
        if(count<n) n=count;
        uint32_t mask=UINT32_MAX>>(GROUP-n);
        if((o->modified[f%2]>>offset)&mask) return 1;
        first+=n;
        count-=n;
    }
    return 0;
}

int ps_86o_read(ps_86o *o,uint32_t lba,void *data,uint32_t capacity)
{
    if(!data || !locate(o,lba)) return 0;
    unsigned i=lba%GROUP;
    if(capacity<o->size[i]) return 0;
    memcpy(data,o->slot[i]+4,o->size[i]);
    return (int)o->size[i];
}
int ps_86o_defects(ps_86o *o,uint32_t lba,ps_86o_defect *out,unsigned capacity)
{
    if((!out && capacity) || !locate(o,lba)) return -1;
    unsigned i=lba%GROUP;
    const uint8_t *p=o->slot[i];
    unsigned count=get16(p);
    if(!out) return (int)count;
    if(count>capacity) return -1;
    p+=4+o->size[i];
    for(unsigned j=0;j<count;j++,p+=12) {
        int32_t shift=(int32_t)get16(p+8);
        if(shift>=32768) shift-=65536;
        out[j]=(ps_86o_defect){get32(p),get32(p+4),(int16_t)shift,(uint16_t)get16(p+10)};
    }
    return (int)count;
}
int ps_86o_override(ps_86o *o,uint32_t lba,uint8_t *out,unsigned capacity_bytes)
{
    if((!out && capacity_bytes) || !locate(o,lba)) return -1;
    unsigned i=lba%GROUP;
    if(!get16(o->slot[i]+2)) return 0;
    unsigned bits=cells(o);
    if(out && capacity_bytes<bits/8) return -1;
    if(out) memcpy(out,o->map[i],bits/8);
    return (int)bits;
}
int ps_86o_verify(ps_86o *o)
{
    if(!o || o->writing) return 0;
    for(unsigned f=0;f<o->frames;f++)
        if(!decode_frame(o,f)) return 0;
    return 1;
}

ps_86o *ps_86o_create(const char *path,unsigned kind,const ps_86o_track *tracks,unsigned count)
{
    if(!path || !*path || !tracks || !count || count>PS_86O_MAX_TRACKS) return NULL;
    ps_86o *o=calloc(1,sizeof *o);
    if(!o) return NULL;
    o->kind=kind;
    o->channel=CHANNEL;
    o->count=count;
    memcpy(o->track,tracks,count*sizeof(*tracks));
    if(!geometry(o) || !allocate(o)) goto fail;
    o->writing=1;
    o->file=h_file(path,"wbx");
    if(!o->file) goto fail;
    for(unsigned i=0;i<count;i++) {
        const ps_86o_track *t=&tracks[i];
        uint8_t *p=o->directory+i*TRACK;
        put32(p,t->number); put32(p+4,t->session); put32(p+8,t->control);
        put32(p+12,t->first_lba); put32(p+16,t->sectors);
        put32(p+20,t->sector_size); put32(p+24,t->pregap);
    }
    if(fseeko(o->file,HEADER+directory_size(o),SEEK_SET)) goto fail;
    return o;
fail:
    ps_86o_close(o);
    return NULL;
}

static int flush_group(ps_86o *o)
{
    uint8_t *p=entry(o,(o->next-1)/GROUP);
    int64_t offset=ftello(o->file);
    if(offset<0) return 0;
    size_t n=ZSTD_compress(o->compressed,ZSTD_compressBound(FRAME),o->raw,o->used,3);
    if(ZSTD_isError(n)) return 0;
    const uint8_t *data=o->compressed;
    if(n>=o->used) {
        data=o->raw;
        n=o->used;
    }
    put64(p,(uint64_t)offset); put32(p+8,(unsigned)n); put32(p+12,o->used);
    put32(p+16,ps_tile_digest(o->raw,o->used));
    if(fwrite(data,1,n,o->file)!=n) return 0;
    o->used=0;
    return 1;
}

static unsigned save_map(ps_86o *o,uint8_t *p,uint8_t *tag,const uint8_t *map,
                         const uint8_t *data,unsigned bytes)
{
    const unsigned bits=cells(o),size=bits/8;
    uint8_t *nominal=o->map[0];
    unsigned count=0;
    if(ps_86o_nominal(o,o->next,data,bytes,nominal,size)==(int)bits) {
        for(unsigned j=0;j<size;j++) {
            uint8_t mask=nominal[j]^map[j];
            if(!mask) continue;
            if(3*(count+1)>=size) goto literal;
            put16(p+4+3*count,j);
            p[6+3*count]=mask;
            count++;
        }
        /* An explicit, bit-identical master still requests a channel
         * readback. Preserve that intent in the tag and checksum. */
        put32(p,ps_tile_digest(map,size));
        put16(tag,count ? count : EXACT);
        return 4+3*count;
    }
literal:
    put16(tag,LITERAL);
    put32(p,ps_tile_digest(map,size));
    memcpy(p+4,map,size);
    return 4+size;
}

int ps_86o_append(ps_86o *o,const void *data,unsigned bytes,const ps_86o_defect *defects,
                  unsigned count,const uint8_t *transitions,unsigned bits)
{
    if(!o || !o->writing || o->failed || o->next>=o->sectors || !data ||
       bytes!=bytes_at(o,o->next) || count>PS_86O_MAX_DEFECTS || (count && !defects) ||
       bits!=(transitions ? cells(o) : 0)) return 0;
    for(unsigned j=0;j<count;j++)
        if(!valid_defect(o,defects[j].first_cell,defects[j].cell_count,
                         defects[j].reflectivity_q15)) return 0;
    uint8_t *p=o->raw+o->used;
    put16(p,count); put16(p+2,0);
    uint8_t *tag=p+2;
    memcpy(p+4,data,bytes);
    p+=4+bytes;
    for(unsigned j=0;j<count;j++,p+=12) {
        put32(p,defects[j].first_cell); put32(p+4,defects[j].cell_count);
        put16(p+8,(uint16_t)defects[j].edge_shift_q8);
        put16(p+10,defects[j].reflectivity_q15);
    }
    if(bits) p+=save_map(o,p,tag,transitions,data,bytes);
    o->used=(unsigned)(p-o->raw);
    o->next++;
    if(o->next%GROUP==0 || o->next==o->sectors)
        if(!flush_group(o)) o->failed=1;
    return !o->failed;
}

int ps_86o_finish(ps_86o *o)
{
    if(!o) return 0;
    int ok=0;
    if(o->writing && !o->failed && o->next==o->sectors) {
        const int64_t end=ftello(o->file);
        const unsigned n=directory_size(o);
        uint8_t header[HEADER]={0};
        memcpy(header,"86OI",4);
        put32(header+4,VERSION); put32(header+8,o->kind==PS_CD ? 1 : 2);
        put32(header+12,o->count); put32(header+16,o->sectors); put32(header+20,GROUP);
        put64(header+24,(uint64_t)end); put32(header+32,CHANNEL);
        put32(header+36,ps_tile_digest(o->directory,n));
        put32(header+60,ps_tile_digest(header,60));
        /* Write the signature last so an interrupted pack is not recognized. */
        ok=end>=0 && !fseeko(o->file,HEADER,SEEK_SET) &&
           fwrite(o->directory,1,n,o->file)==n && !fflush(o->file) &&
           !fseeko(o->file,0,SEEK_SET) && fwrite(header,1,HEADER,o->file)==HEADER;
    }
    if(fclose(o->file)) ok=0;
    o->file=NULL;
    ps_86o_close(o);
    return ok;
}

int ps_86o_pack_iso(const char *src,const char *dst,unsigned kind)
{
    if(!src || !*src) return 0;
    FILE *f=h_file(src,"rb");
    if(!f) return 0;
    int64_t size=fseeko(f,0,SEEK_END) ? -1 : ftello(f);
    if(size<=0 || size%2048 || size/2048>LIMIT || fseeko(f,0,SEEK_SET)) {
        fclose(f);
        return 0;
    }
    ps_86o_track t={1,1,4,0,(uint32_t)(size/2048),2048,0};
    ps_86o *o=ps_86o_create(dst,kind,&t,1);
    uint8_t data[2048];
    int ok=o!=NULL;
    for(unsigned i=0;ok && i<t.sectors;i++)
        ok=fread(data,1,sizeof data,f)==sizeof data &&
           ps_86o_append(o,data,sizeof data,NULL,0,NULL,0);
    if(fgetc(f)!=EOF || ferror(f)) ok=0;
    if(fclose(f)) ok=0;
    if(ok) return ps_86o_finish(o);
    ps_86o_close(o);
    return 0;
}

int ps_86o_unpack_iso(const char *src,const char *dst)
{
    if(!dst || !*dst) return 0;
    ps_86o *o=ps_86o_open(src);
    if(!o || o->count!=1 || o->track[0].sector_size!=2048) {
        ps_86o_close(o);
        return 0;
    }
    FILE *f=h_file(dst,"wbx");
    int ok=f!=NULL;
    uint8_t data[2048];
    for(unsigned i=0;ok && i<o->sectors;i++)
        ok=ps_86o_read(o,i,data,sizeof data)==2048 && fwrite(data,1,sizeof data,f)==sizeof data;
    if(f && fclose(f)) ok=0;
    ps_86o_close(o);
    return ok;
}
