/* SPDX-License-Identifier: GPL-3.0-or-later
 * Local OCFS2, single slot. Field references: ocfs2-tools b6c3fa9,
 * ocfs2_fs.h, mkfs.ocfs2/mkfs.c and libocfs2/mkjournal.c.
 * All disk addresses are partition relative Common V2 block numbers.
 */
enum { CPG=(B-64)*8, MAX_GROUPS=17, FILES=(B-56)/16, NAME_LIMIT=255, RUNS=(B-208)/16,
       GLOBAL=4, ROOT, SYS, BAD, INODEMAP, SLOT, HEART,
       BITMAP, ORPHAN, EXTENTMAP, USERMAP, JOURNAL, LOCAL, TRUNC,
       SUB=GLOBAL+32, LOST=SUB+1, RDIR=SUB+1024, SDIR, ODIR, LDIR,
       SLOTDATA, HEARTDATA, LOG=HEARTDATA+256, JLEN=2048, FIRST=LOG+JLEN };
typedef struct {unsigned at,n;} Run;
typedef struct {
    char name[NAME_LIMIT+1];
    unsigned len,size,count,stamp;
    Run run[RUNS];
} File;
typedef struct {
    unsigned end,gen,created,groups,free;
    uint8_t uuid[16],label[64];
    File file[FILES];
} State;
typedef struct {uint8_t group[MAX_GROUPS][B];uint8_t sys[B],user[B];} Maps;
static void copy_bytes(void*d,const void*s,unsigned n){uint8_t*p=d;const uint8_t*q=s;while(n--)*p++=*q++;}
static void clear_bytes(void*p,unsigned n){clear(p,n);}
static int disk_block(const Volume*v,unsigned b,uint8_t*p)
{return read_bytes(v->h,(uint64_t)b*B,p,B);}
static void p16(uint8_t *p,unsigned x){p[0]=(uint8_t)x;p[1]=(uint8_t)(x>>8);}
static void p32(uint8_t *p,unsigned x){p16(p,x);p16(p+2,x>>16);}
static void p64(uint8_t *p,uint64_t x){p32(p,(unsigned)x);p32(p+4,(unsigned)(x>>32));}
static void *reserve(const Volume *v,size_t n){return v->h->allocate(v->h->context,n);}
static void release(const Volume *v,void *p){if(p)v->h->release(v->h->context,p);}
static unsigned now(const Volume *v)
{return v->h->realtime_ns?(unsigned)(v->h->realtime_ns(v->h->context)/1000000000u):0;}
static int barrier(const Volume *v){return v->h->flush(v->h->context)?IFS_FS_IO_ERROR:0;}
static int raw_write(const Volume *v,unsigned b,const uint8_t *page)
{
    if(v->h->cancelled&&v->h->cancelled(v->h->context))return IFS_FS_BUSY;
    return ifs_fs_host_write_bytes_v2(v->h,(uint64_t)b*B,page,B);
}
static int page_io(const Volume *v,unsigned block,const uint8_t *page,int verify)
{
    int rc=verify?0:raw_write(v,block,page);if(rc)return rc;
    uint8_t actual[B];rc=disk_block(v,block,actual);if(rc)return rc;
    if(!equal(actual,page,B))return verify?IFS_FS_CORRUPT:IFS_FS_IO_ERROR;
    return 0;
}
static unsigned blocks(unsigned size){return (size+B-1)/B;}

static void big(uint8_t *p,uint32_t x)
{p[0]=(uint8_t)(x>>24);p[1]=(uint8_t)(x>>16);p[2]=(uint8_t)(x>>8);p[3]=(uint8_t)x;}
static unsigned ino(unsigned i){return LOST+1+i;}
static unsigned grp(unsigned i){return i?i*CPG:3;}
static int geometry(const Volume *v,State *s)
{
    uint64_t bytes=v->h->volume_bytes;
    if(bytes<(128u<<20)||bytes>(UINT64_C(2)<<30)||bytes%B||
       B%v->h->logical_sector_bytes)return IFS_FS_UNSUPPORTED;
    clear_bytes(s,sizeof(*s));s->end=(unsigned)(bytes/B);
    s->groups=(s->end+CPG-1)/CPG;
    return s->groups<=MAX_GROUPS?0:IFS_FS_UNSUPPORTED;
}
static void build_sb(const State *s,uint8_t *p)
{
    clear(p,B);copy_bytes(p,"OCFSV2",6);p32(p+8,s->gen);p32(p+12,UINT32_MAX);
    p32(p+20,s->end);p32(p+44,0x31);p64(p+56,s->created);p64(p+64,s->created);
    p64(p+80,2);p32(p+96,s->gen);
    p+=192;p16(p+2,90);p16(p+6,20);p64(p+16,s->created);
    p32(p+28,2);p32(p+32,8);p64(p+40,ROOT);p64(p+48,SYS);
    p32(p+56,12);p32(p+60,12);p16(p+64,1);p64(p+72,3);
    copy_bytes(p+80,s->label,64);copy_bytes(p+144,s->uuid,16);
}
static void journal_super(const State *s,uint8_t *p,unsigned seq,unsigned start)
{
    clear(p,B);big(p,0xc03b3998);big(p+4,4);big(p+12,B);big(p+16,JLEN);
    big(p+20,1);big(p+24,seq);big(p+28,start);
    copy_bytes(p+48,s->uuid,16);big(p+64,1);
}
static void group(uint8_t *p,unsigned addr,unsigned owner,unsigned bits,unsigned j,unsigned gen)
{
    clear(p,B);copy_bytes(p,"GROUP01",7);p16(p+8,B-64);p16(p+10,bits);
    p16(p+12,bits);p16(p+14,j);p32(p+16,gen);p64(p+32,owner);p64(p+40,addr);
}
static int claim(uint8_t *p,unsigned bit)
{
    if(bit>=le16(p+10)||!le16(p+12))return IFS_FS_CORRUPT;
    unsigned mask=1u<<(bit%8);
    uint8_t *byte=p+64+bit/8;
    if(*byte&mask)return IFS_FS_CORRUPT;
    *byte|=(uint8_t)mask;p16(p+12,le16(p+12)-1);return 0;
}
static int describe(State *s,Maps *m)
{
    /* '.' and '..' use 16 bytes apiece. 'lost+found' uses 24. */
    unsigned room=B-56;
    for(unsigned j=0;j<FILES;j++)if(s->file[j].len){
        unsigned bytes=(12+s->file[j].len+3)&~3u;
        if(bytes>room)return IFS_FS_NO_SPACE;
        room-=bytes;
    }
    int rc=0;
    group(m->sys,GLOBAL,INODEMAP,32,0,s->gen);
    group(m->user,SUB,USERMAP,1024,0,s->gen);
    for(unsigned j=GLOBAL;j<=TRUNC&&!rc;j++)rc=claim(m->sys,j-GLOBAL);
    if(!rc)rc=claim(m->user,0);
    if(!rc)rc=claim(m->user,1);
    for(unsigned j=0;!rc&&j<s->groups;j++){
        unsigned n=s->end-j*CPG;if(n>CPG)n=CPG;
        group(m->group[j],grp(j),BITMAP,n,j,s->gen);
        if(j)rc=claim(m->group[j],0);
    }
    for(unsigned b=0;b<FIRST&&!rc;b++)rc=claim(m->group[0],b);
    for(unsigned i=0;!rc&&i<FILES;i++){
        const File *f=s->file+i;if(!f->len)continue;
        rc=claim(m->user,ino(i)-SUB);
        unsigned n=blocks(f->size),seen=0;
        for(unsigned j=0;!rc&&j<f->count;j++){
            Run r=f->run[j];
            if(!r.n||r.n>n-seen||r.at<FIRST||r.at>=s->end||r.n>s->end-r.at)
                return IFS_FS_CORRUPT;
            for(unsigned k=r.at;k<r.at+r.n&&!rc;k++)rc=claim(m->group[k/CPG],k%CPG);
            seen+=r.n;
        }
        if(seen!=n)return IFS_FS_CORRUPT;
    }
    if(rc)return rc;
    s->free=0;for(unsigned j=0;j<s->groups;j++)s->free+=le16(m->group[j]+12);
    return 0;
}
static void base_inode(const State *s,unsigned b,uint8_t *p,unsigned mode,
                       unsigned flags,unsigned n,unsigned size,unsigned links,unsigned stamp)
{
    clear(p,B);copy_bytes(p,"INODE01",7);p32(p+8,s->gen);p16(p+12,b<SUB?65535:0);
    p16(p+14,b-(b<SUB?GLOBAL:SUB));p32(p+20,n);p64(p+32,size);
    p16(p+40,mode);p16(p+42,links);p32(p+44,flags|(b<SUB?17u:1u));
    p64(p+48,stamp);p64(p+56,stamp);p64(p+64,stamp);p64(p+80,b);p32(p+96,s->gen);
}
static void chain(uint8_t *p,unsigned i,const uint8_t *group)
{
    uint8_t *r=p+208+i*16;
    p32(r,le16(group+12));p32(r+4,le16(group+10));p64(r+8,le64(group+40));
    p16(p+198,i+1);
}
static void extent(uint8_t *p,unsigned k,unsigned logical,unsigned b,unsigned n)
{
    p16(p+196,k+1);
    uint8_t *r=p+208+k*16;p32(r,logical);p16(r+4,n);p64(r+8,b);
}
static void system_inode(const State *s,const Maps *m,unsigned b,uint8_t *p)
{
    unsigned n=0,at=0,flags=0,dir=0;
    switch(b){
    case ROOT: at=RDIR;n=1;dir=1;break;
    case SYS: at=SDIR;n=1;dir=1;break;
    case LOST: at=LDIR;n=1;dir=1;break;
    case ORPHAN: at=ODIR;n=1;dir=1;break;
    case JOURNAL: at=LOG;n=JLEN;flags=256;break;
    case SLOT: at=SLOTDATA;n=1;break;
    case HEART: at=HEARTDATA;n=256;flags=512;break;
    case LOCAL: flags=192;break;
    case TRUNC: flags=2048;break;
    case BITMAP: case INODEMAP: case USERMAP: case EXTENTMAP:
        flags=0x480;n=b==BITMAP?s->end:b==INODEMAP?32:b==USERMAP?1024:0;break;
    }
    base_inode(s,b,p,dir?0040755:0100644,flags,n,n*B,dir?2+(b==ROOT||b==SYS):1,s->created);
    if(b==LOCAL){p16(p+196,B-208);return;}
    if(b==TRUNC){p16(p+192,(B-200)/8);return;}
    if(flags==0x480){
        p32(p+188,n);p16(p+192,b==BITMAP?CPG:b==INODEMAP?32:1024);
        p16(p+194,1);p16(p+196,(B-208)/16);
        if(b==BITMAP){
            p32(p+184,n-s->free);
            for(unsigned j=0;j<s->groups;j++)chain(p,j,m->group[j]);
        }else if(n){
            const uint8_t *g=b==INODEMAP?m->sys:m->user;
            p32(p+184,n-le16(g+12));chain(p,0,g);
        }
        return;
    }
    p16(p+194,(B-208)/16);
    if(n)extent(p,0,0,at,n);
}
static unsigned entry(uint8_t *p,unsigned b,unsigned type,const char *name,unsigned n)
{
    unsigned len=(12+n+3)&~3u;p64(p,b);p16(p+8,len);p[10]=(uint8_t)n;p[11]=(uint8_t)type;
    copy_bytes(p+12,name,n);return len;
}
static void directory(const State *s,unsigned b,uint8_t *p)
{
    clear(p,B);
    unsigned off=0,last=0;
#define ITEM(a,t,name) do{last=off;off+=entry(p+off,a,t,name,sizeof(name)-1);}while(0)
    ITEM(b,2,".");ITEM((b==LOST?ROOT:b==ORPHAN?SYS:b),2,"..");
    if(b==ROOT){
        ITEM(LOST,2,"lost+found");
        for(unsigned i=0;i<FILES;i++){
            const File *f=s->file+i;
            if(f->len){last=off;off+=entry(p+off,ino(i),1,f->name,f->len);}
        }
    }else if(b==SYS){
        ITEM(BAD,1,"bad_blocks");ITEM(INODEMAP,1,"global_inode_alloc");ITEM(SLOT,1,"slot_map");
        ITEM(HEART,1,"heartbeat");ITEM(BITMAP,1,"global_bitmap");ITEM(ORPHAN,2,"orphan_dir:0000");
        ITEM(EXTENTMAP,1,"extent_alloc:0000");ITEM(USERMAP,1,"inode_alloc:0000");
        ITEM(JOURNAL,1,"journal:0000");ITEM(LOCAL,1,"local_alloc:0000");ITEM(TRUNC,1,"truncate_log:0000");
    }
#undef ITEM
    p16(p+last+8,B-last);
}
static int format_impl(const IfsFsHostRuntimeV2 *h,uint32_t variant,const char *label,uint32_t flags)
{
    if(!ifs_fs_host_v2_valid(h))return IFS_FS_INVALID;
    if(h->capabilities&IFS_FS_HOST_READ_ONLY)return IFS_FS_ACCESS;
    if(variant!=12||flags)return IFS_FS_UNSUPPORTED;
    Volume v={.h=h};
    State *s=reserve(&v,sizeof(*s));if(!s)return IFS_FS_NO_MEMORY;
    Maps *m=reserve(&v,sizeof(*m));if(!m){release(&v,s);return IFS_FS_NO_MEMORY;}
    int rc=geometry(&v,s);
    if(!rc&&label)for(unsigned j=0;label[j];j++){
        if(j>=63||label[j]<32||label[j]>126){rc=IFS_FS_INVALID;break;}
        s->label[j]=(uint8_t)label[j];
    }
    if(!rc)rc=ifs_fs_host_random_bytes_v2(h,s->uuid,16);
    if(!rc){
        s->uuid[6]=(s->uuid[6]&15)|64;s->uuid[8]=(s->uuid[8]&63)|128;
        s->gen=le32(s->uuid)|1u;s->created=now(&v);rc=describe(s,m);
    }
    uint8_t page[B];clear(page,B);
    if(!rc)rc=page_io(&v,2,page,0);
    if(!rc)rc=barrier(&v);
    for(unsigned b=0;b<FIRST&&!rc;b++)if(b!=2)rc=raw_write(&v,b,page);
    for(unsigned j=0;!rc&&j<s->groups;j++)rc=page_io(&v,grp(j),m->group[j],0);
    if(!rc)rc=page_io(&v,GLOBAL,m->sys,0);
    if(!rc)rc=page_io(&v,SUB,m->user,0);
    for(unsigned b=ROOT;!rc&&b<=TRUNC;b++){system_inode(s,m,b,page);rc=page_io(&v,b,page,0);}
    if(!rc){system_inode(s,m,LOST,page);rc=page_io(&v,LOST,page,0);}
    for(unsigned b=RDIR;!rc&&b<=LDIR;b++){
        directory(s,b==RDIR?ROOT:b==SDIR?SYS:b==ODIR?ORPHAN:LOST,page);
        rc=page_io(&v,b,page,0);
    }
    if(!rc){clear(page,B);for(unsigned j=0;j<510;j++)page[j]=255;rc=page_io(&v,SLOTDATA,page,0);}
    if(!rc){journal_super(s,page,1,0);rc=page_io(&v,LOG,page,0);}
    if(!rc)rc=barrier(&v);
    if(!rc){build_sb(s,page);rc=page_io(&v,2,page,0);}
    if(!rc)rc=barrier(&v);
    if(!rc){uint32_t found=0;rc=probe(h,&found);}
    release(&v,m);release(&v,s);return rc;
}
static int profile(IfsFsFormatProfileV2 *p)
{
    if(!p||p->structure_bytes<sizeof(*p))return IFS_FS_INVALID;
    *p=(IfsFsFormatProfileV2){.structure_bytes=sizeof(*p),
        .flags=IFS_FS_FORMAT_ACCEPTS_LABEL|IFS_FS_FORMAT_REQUIRE_CHECK,
        .format_variant=12,.probe_variant=12,.exact_block_bytes=B,
        .layout=IFS_FS_LAYOUT_MULTI_EXTENT,.minimum_bytes=128u<<20,
        .recommended_bytes=256u<<20,.maximum_bytes=UINT64_C(2)<<30};
    return 0;
}
static const IfsFsFormatProfileOpsV2 format_ops={
    .header={2,sizeof(format_ops),IFS_FS_GROUP_FORMAT_PROFILE,0,IFS_FS_FORMAT_PROFILE_DEFAULT},
    .get_default=profile};
