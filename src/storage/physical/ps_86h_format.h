/* SPDX-License-Identifier: GPL-2.0-or-later
 * Common 86H framing, I/O and tile codecs for the player and converter.
 * Included after the private image state in each implementation. */
enum { JHEAD=36, JTAIL=12, JMAX=16*1024*1024 };
FILE *h_file(const char *path,const char *mode){
#ifdef _WIN32
    int len=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,path,-1,NULL,0);
    wchar_t *w=len?malloc(sizeof *w*len):NULL;
    FILE *f=NULL;
    if(w&&MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,path,-1,w,len))
        f=!strcmp(mode,"r+b")?_wfsopen(w,L"r+b",_SH_DENYWR):
            _wfopen(w,!strcmp(mode,"rb")?L"rb":L"wbx");
    int err=errno;free(w);errno=err;return f;
#else
    FILE *f=fopen(path,mode);
    if(f&&!strcmp(mode,"r+b")&&flock(fileno(f),LOCK_EX|LOCK_NB)){fclose(f);return NULL;}
    return f;
#endif
}
static uint32_t u32(const byte *p){
    return p[0]|(p[1]<<8)|(p[2]<<16)|((uint32_t)p[3]<<24);
}
static uint64_t u64(const byte *p){return u32(p)|((uint64_t)u32(p+4)<<32);}
static void wr(byte *p,uint32_t x){for(int i=0;i<4;i++)p[i]=(byte)(x>>(8*i));}
static void wide(byte *p,uint64_t x){wr(p,(uint32_t)x);wr(p+4,(uint32_t)(x>>32));}
static int add(Buffer *b,const void *p,unsigned n){
    if(n>META_MAX-b->n)return 0;
    if(b->n+n>b->cap){
        unsigned cap=(b->n+n)*2;
        byte *tmp=realloc(b->data,cap);
        if(!tmp)return 0;
        b->data=tmp;b->cap=cap;
    }
    if(n)memcpy(b->data+b->n,p,n);
    b->n+=n;return 1;
}
static int frame(FILE *f,uint64_t offset,unsigned len,unsigned digest,byte *dst,unsigned bytes){
    byte *src=malloc(len);
    int ok=src&&!fseeko(f,offset,SEEK_SET)&&fread(src,1,len,f)==len&&
        ps_tile_digest(src,len)==digest&&ZSTD_decompress(dst,bytes,src,len)==bytes;
    free(src);return ok;
}
int h_embedded(ps_h *h){return h&&!!(h->flags&IMAGE);}
static int read_base(ps_h *h,unsigned band){
    if(band>=h->bands)return 0;
    if(h->current==band)return 1;
    h->current=UINT32_MAX;
    byte *d=h->dir+band*ENTRY;
    unsigned len=u32(d+8);
    h_track *t=&h->track;memset(t,0,sizeof *t);
    if(!len){h->current=band;return 1;}
    byte *tmp=NULL,*raw=NULL;
    const byte *buf;
    int ok=0;
    if(h->map)buf=h->map+u64(d);
    else{
        tmp=malloc(len);
        if(!tmp||fseeko(h->f,u64(d),SEEK_SET)||fread(tmp,1,len,h->f)!=len)goto done;
        buf=tmp;
    }
    if(ps_tile_digest(buf,len)!=u32(d+12)||memcmp(buf,"TRK1",4)||u32(buf+4)!=band)goto done;
    unsigned n=u32(buf+16),size=u32(buf+20);
    t->mask=u64(buf+8);t->n=n;
    if(!t->mask||((h->flags&COMPLETE)&&t->mask!=UINT64_MAX)||n>PS_DOMAIN_LIMIT||!size||size>H_RAW_MAX)goto done;
    for(unsigned i=0;i<64;i++)t->passes[i]=u32(buf+32+i*4);
    if(!h->cache)h->cache=malloc(sizeof(ps_domain)*PS_DOMAIN_LIMIT);
    raw=malloc(size>14*n?size:14*n);
    if(!h->cache||!raw||ZSTD_decompress(raw,size,buf+TRACK,len-TRACK)!=size||
       !h_decode(raw,size,h->cache,n))goto done;
    for(unsigned i=0;i<n;i++)if(!(t->mask&(UINT64_C(1)<<(h->cache[i].at/TILE))))goto done;
    ps_tile_encode(2,h->cache,n,raw);
    if(ps_tile_digest(raw,n*14)!=u32(buf+24))goto done;
    h->current=band;ok=1;
done:
    free(raw);free(tmp);return ok;
}
static int decode_journal_tile(unsigned tile,const byte *b,unsigned len,ps_domain *v){
    if(len<14||b[0]!=2)return ps_tile_decode(PS_TILE_NATIVE,tile,b,len,v);
    unsigned n=u32(b+1),size=u32(b+5);
    if(n<256||n>4096||!size||size>8192+36*n)return -1;
    byte *buf=malloc(8192+36*n);
    int ok=buf&&ZSTD_decompress(buf,size,b+13,len-13)==size&&h_decode(buf,size,v,n)&&
           v[0].at/TILE==tile&&v[n-1].at/TILE==tile;
    if(ok){
        ps_tile_encode(2,v,n,buf);
        ok=ps_tile_digest(buf,14*n)==u32(b+9);
    }
    free(buf);return ok?(int)n:-1;
}

static int unpack_journal(ps_h *h,uint64_t length,
                          int (*apply)(ps_h *,const byte *,unsigned,uint64_t)){
    while(h->end<length){
        byte header[JHEAD],footer[JTAIL];
        uint64_t room=length-h->end;
        if(fseeko(h->f,h->end,SEEK_SET))return 0;
        size_t want=room<JHEAD?(size_t)room:JHEAD;
        if(fread(header,1,want,h->f)!=want||memcmp(header,"86HJ",want<4?want:4))return 0;
        if(want<JHEAD){h->torn=1;break;}
        unsigned len=u32(header+28);
        if(memcmp(header+4,h->identity,16)||u64(header+20)!=h->end||
            !len||len>JMAX||u32(header+32)!=ps_tile_digest(header,32))return 0;
        if(room<JHEAD+len+JTAIL){h->torn=1;break;}
        byte *payload=malloc(len);
        if(!payload)return 0;
        int ok=fread(payload,1,len,h->f)==len&&fread(footer,1,JTAIL,h->f)==JTAIL&&
            !memcmp(footer,"86HC",4)&&u32(footer+4)==len&&
            u32(footer+8)==ps_tile_digest(payload,len)&&
            apply(h,payload,len,h->end+JHEAD);
        free(payload);
        if(!ok)return 0;
        h->end+=JHEAD+len+JTAIL;
    }
    return 1;
}

/* Check the immutable directory before using any offset or size. */
static byte *read_directory(ps_h *h,byte *head,uint64_t length)
{
    if(fseeko(h->f,0,SEEK_SET)||fread(head,1,HEADER,h->f)!=HEADER||
       memcmp(head,"86BH\1\0\200\0",8)||u32(head+124)!=ps_tile_digest(head,124))return NULL;
    unsigned cyl=u32(head+12),size=u32(head+28);
    unsigned heads=u32(head+16);
    h->current=UINT32_MAX;h->spt=u32(head+20);h->flags=u32(head+8);
    h->params=(h_params){u32(head+24),h->spt,u32(head+56),0};
    if(!cyl||cyl>65536||!heads||heads>256||size>META_MAX||!size||h->flags>7||
       h->spt>255||((h->flags&IMAGE)&&(!h->spt||h->spt>64)))return NULL;
    h->bands=cyl*heads;
    uint64_t off=HEADER+size+ENTRY*h->bands;
    h->end=u64(head+40);
    memcpy(h->identity,head+64,16);
    if(h->end<off||length<h->end)return NULL;
    byte *meta=malloc(size);h->dir=malloc(ENTRY*h->bands);
    if(!meta||!h->dir||fread(meta,1,size,h->f)!=size||fread(h->dir,ENTRY,h->bands,h->f)!=h->bands||
       ps_tile_digest(meta,size)!=u32(head+32)||ps_tile_digest(h->dir,ENTRY*h->bands)!=u32(head+36))goto fail;
    for(unsigned b=0;b<h->bands;b++){
        const byte *d=h->dir+ENTRY*b;
        unsigned len=u32(d+8),img=u32(d+16);
        if(!!img!=!!(h->flags&IMAGE)||img>65536||len>TRACK+ZSTD_compressBound(H_RAW_MAX)||
           (len&&len<=TRACK)||(!len&&(h->flags&COMPLETE))||u64(d)!=off)goto fail;
        off+=len+img;
    }
    if(off==h->end)return meta;
fail:
    free(meta);return NULL;
}
