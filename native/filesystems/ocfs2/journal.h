/* SPDX-License-Identifier: GPL-3.0-or-later
 * Local OCFS2. Regenerate the entire supported namespace and both
 * allocator levels before enabling writes. Logged targets are admitted
 * only if they match a reconstructed metadata record byte for byte.
 */
enum { TX_MAX=MAX_GROUPS+5 };
typedef struct {
    unsigned count,addr[TX_MAX],seen[TX_MAX];
    uint8_t data[TX_MAX][B];
} Batch;

static int legal(const char *name,unsigned n)
{
    if(n==10&&equal((const uint8_t *)name,(const uint8_t *)"lost+found",10))return 0;
    if(!n||n>NAME_LIMIT||(n==1&&name[0]=='.')||
       (n==2&&name[0]=='.'&&name[1]=='.'))return 0;
    for(unsigned i=0;i<n;i++)if(name[i]<32||name[i]>126||name[i]=='/')return 0;
    return 1;
}
static int add_run(File *f,unsigned b,unsigned n)
{
    if(!n)return 0;
    if(f->count){
        Run *last=f->run+f->count-1;
        if(last->at+last->n==b){last->n+=n;return 0;}
    }
    if(f->count>=RUNS)return IFS_FS_NO_SPACE;
    f->run[f->count++]=(Run){b,n};return 0;
}

static unsigned ptr_at(const File *f,unsigned k)
{
    for(unsigned j=0;j<f->count;j++){
        if(k<f->run[j].n)return f->run[j].at+k;
        k-=f->run[j].n;
    }
    return 0;
}
static int read_view(const Volume *v,unsigned b,uint8_t *page)
{
    Batch *log=v->pending;
    if(log)for(unsigned j=0;j<log->count;j++)if(log->addr[j]==b){
        copy_bytes(page,log->data[j],B);return 0;
    }
    return disk_block(v,b,page);
}
static int record_page(const Volume *v,Batch *next,unsigned b,const uint8_t *data)
{
    uint8_t old[B];int rc=read_view(v,b,old);if(rc)return rc;
    if(!next){
        if(!equal(old,data,B))return IFS_FS_CORRUPT;
        Batch *log=v->pending;
        if(log)for(unsigned j=0;j<log->count;j++)if(log->addr[j]==b)log->seen[j]=1;
        return 0;
    }
    if(equal(old,data,B))return 0;
    if(next->count>=TX_MAX)return IFS_FS_NO_SPACE;
    unsigned i=next->count++;
    next->addr[i]=b;copy_bytes(next->data[i],data,B);return 0;
}

static void user_page(const State *s,unsigned i,uint8_t *p)
{
    const File *f=s->file+i;
    base_inode(s,ino(i),p,0100644,0,blocks(f->size),f->size,1,f->stamp);
    p16(p+194,(B-208)/16);
    unsigned at=0;
    for(unsigned j=0;j<f->count;j++){
        extent(p,j,at,f->run[j].at,f->run[j].n);
        at+=f->run[j].n;
    }
}
static int render(Volume *v,State *s,Batch *out)
{
    Maps *m=reserve(v,sizeof(*m));if(!m)return IFS_FS_NO_MEMORY;
    int rc=describe(s,m);
    for(unsigned j=0;!rc&&j<s->groups;j++)rc=record_page(v,out,grp(j),m->group[j]);
    if(!rc&&!out)rc=record_page(v,NULL,GLOBAL,m->sys);
    if(!rc)rc=record_page(v,out,SUB,m->user);
    uint8_t p[B];
    for(unsigned b=ROOT;!rc&&b<=TRUNC;b++){
        if(out&&b!=USERMAP&&b!=BITMAP)continue;
        system_inode(s,m,b,p);
        if(b==JOURNAL&&v->dirty)p32(p+184,1);
        rc=record_page(v,out,b,p);
    }
    if(!out&&!rc){system_inode(s,m,LOST,p);rc=record_page(v,NULL,LOST,p);}
    release(v,m);
    for(unsigned b=RDIR;!rc&&b<=(out?RDIR:LDIR);b++){
        directory(s,b==RDIR?ROOT:b==SDIR?SYS:b==ODIR?ORPHAN:LOST,p);
        rc=record_page(v,out,b,p);
    }
    if(!rc&&!out){
        clear(p,B);for(unsigned j=0;j<510;j++)p[j]=255;
        rc=record_page(v,NULL,SLOTDATA,p);
    }
    /* A freed inode must lose its valid flag in the transaction that
     * releases its allocator bit. Otherwise a checker can resurrect a
     * removed file whose former data blocks have already been reused. */
    for(unsigned i=0;!rc&&i<FILES;i++){
        if(out&&equal((const uint8_t *)(s->file+i),(const uint8_t *)(((State *)v->state)->file+i),sizeof(File)))continue;
        if(s->file[i].len)user_page(s,i,p);
        else clear(p,B);
        rc=record_page(v,out,ino(i),p);
    }
    return rc;
}
static int decode(Volume *v,State *s)
{
    uint8_t p[B],root[B];
    int rc=read_view(v,RDIR,root);if(rc)return rc;
    unsigned last=0;
    for(unsigned off=0;off<B;){
        if(B-off<12)return IFS_FS_CORRUPT;
        const uint8_t *d=root+off;
        unsigned rec=le16(d+8),len=d[10];
        if(rec<12||rec%4||rec>B-off||!len||len>rec-12)return IFS_FS_CORRUPT;
        off+=rec;
        uint64_t b=le64(d);
        if(b==ROOT||b==LOST)continue;
        if(!legal((const char *)d+12,len)||b<ino(0)||b>=ino(FILES))return IFS_FS_UNSUPPORTED;
        unsigned i=(unsigned)b-ino(0);
        if(i<last)return IFS_FS_CORRUPT;
        for(unsigned j=0;j<i;j++)
            if(s->file[j].len==len&&equal((const uint8_t *)s->file[j].name,d+12,len))return IFS_FS_CORRUPT;
        last=i+1;
        File *f=s->file+i;f->len=len;copy_bytes(f->name,d+12,len);
        rc=read_view(v,ino(i),p);if(rc)return rc;
        if(le64(p+32)>(uint64_t)MAX_DATA*B||le16(p+192)||le16(p+196)>RUNS)
            return IFS_FS_UNSUPPORTED;
        f->size=le32(p+32);f->stamp=le32(p+64);
        for(unsigned j=0;j<le16(p+196);j++){
            const uint8_t *r=p+208+j*16;
            unsigned n=le16(r+4);uint64_t at=le64(r+8);
            if(!n||at<FIRST||at>=s->end||n>s->end-at)return IFS_FS_CORRUPT;
            rc=add_run(f,(unsigned)at,n);if(rc)return rc;
        }
    }
    rc=render(v,s,NULL);if(rc)return rc;
    Batch *log=v->pending;
    if(log)for(unsigned j=0;j<log->count;j++)if(!log->seen[j])return IFS_FS_CORRUPT;
    return 0;
}
static int publish_bits(Volume *v,const State *s)
{
    uint8_t page[B];int rc=0;
    for(unsigned j=0;j<s->groups&&!rc;j++){
        rc=read_view(v,grp(j),page);if(rc)break;
        unsigned n=s->end-j*CPG;if(n>CPG)n=CPG;
        copy_bytes(v->allocated+j*(CPG/8),page+64,(n+7)/8);
    }
    if(!rc){v->verified=1;v->free=s->free;}
    return rc;
}
/* Original single-transaction JBD2 writer for the baseline 32-bit tag
 * format. The journal inode dirty bit protects the interval in which
 * the journal may have to be inspected. Transaction data never include
 * the journal inode itself. The descriptor records block numbers and
 * the first tag carries the native journal UUID. */
static void journal_header(uint8_t *p,unsigned type,unsigned seq)
{clear(p,B);big(p,0xc03b3998);big(p+4,type);big(p+8,seq);}
static void descriptor(const State *s,const Batch *q,uint8_t *p,unsigned seq)
{
    journal_header(p,1,seq);
    unsigned off=12;
    for(unsigned j=0;j<q->count;j++){
        big(p+off,q->addr[j]);big(p+off+4,(j?2u:0u)|(j+1==q->count?8u:0u));
        off+=8;
        if(!j){copy_bytes(p+off,s->uuid,16);off+=16;}
    }
}
static int read_log(Volume *v,State *s)
{
    uint8_t p[B],expected[B];
    int rc=disk_block(v,JOURNAL,p);if(rc)return rc;
    v->dirty=le32(p+184);if(v->dirty>1)return IFS_FS_UNSUPPORTED;
    rc=disk_block(v,LOG,p);if(rc)return rc;
    unsigned start=be32(p+28);v->seq=be32(p+24);v->pos=start;
    if(!v->seq||v->seq==UINT32_MAX||start>1||(!v->dirty&&start))return IFS_FS_UNSUPPORTED;
    journal_super(s,expected,v->seq,start);
    if(!equal(p,expected,B))return IFS_FS_UNSUPPORTED;
    if(!v->dirty)return 0;
    Batch *q=reserve(v,sizeof(*q));if(!q)return IFS_FS_NO_MEMORY;
    v->pending=q;q->count=0;
    if(!start)return 0;
    rc=disk_block(v,LOG+1,p);if(rc)return rc;
    if(be32(p)!=0xc03b3998||be32(p+4)!=1||be32(p+8)!=v->seq)return IFS_FS_CORRUPT;
    unsigned off=12;
    for(unsigned j=0;j<TX_MAX;j++){
        unsigned b=be32(p+off),flags=be32(p+off+4);
        if(!((b==3||(!(b%CPG)&&b&&b<s->end))||b==RDIR||b==USERMAP||b==SUB||
             b==BITMAP||(b>=ino(0)&&b<ino(FILES))))return IFS_FS_CORRUPT;
        for(unsigned k=0;k<j;k++)if(q->addr[k]==b)return IFS_FS_CORRUPT;
        q->addr[j]=b;q->seen[j]=0;
        if(flags&8u){q->count=j+1;break;}
        off+=j?8:24;
    }
    if(!q->count)return IFS_FS_CORRUPT;
    descriptor(s,q,expected,v->seq);
    if(!equal(expected,p,B))return IFS_FS_CORRUPT;
    rc=disk_block(v,LOG+2+q->count,p);if(rc)return rc;
    if(!nonzero(p,B)){q->count=0;return 0;}
    journal_header(expected,2,v->seq);
    if(!equal(expected,p,B))return IFS_FS_CORRUPT;
    for(unsigned j=0;j<q->count;j++){
        rc=disk_block(v,LOG+2+j,q->data[j]);if(rc)return rc;
    }
    return 0;
}
static int journal_flag(Volume *v,unsigned dirty)
{
    uint8_t p[B];int rc=disk_block(v,JOURNAL,p);if(rc)return rc;
    p32(p+184,dirty);return page_io(v,JOURNAL,p,0);
}
static int checkpoint(Volume *v,const Batch *q)
{
    int rc=0;uint8_t p[B];
    for(unsigned j=0;!rc&&j<q->count;j++)rc=page_io(v,q->addr[j],q->data[j],0);
    if(!rc)rc=barrier(v);
    if(!rc){
        journal_super(v->state,p,v->seq+1,0);
        rc=page_io(v,LOG,p,0);
    }
    if(!rc)rc=barrier(v);
    if(!rc)rc=journal_flag(v,0);
    if(!rc)rc=barrier(v);
    if(!rc){v->pos=0;v->seq++;}
    return rc;
}
static int commit_state(Volume *v,State *s)
{
    if(v->seq>=UINT32_MAX-2)return IFS_FS_NO_SPACE;
    Batch *q=reserve(v,sizeof(*q));if(!q)return IFS_FS_NO_MEMORY;
    q->count=0;
    int rc=render(v,s,q);
    if(!rc&&q->count){
        uint8_t page[B];descriptor(s,q,page,v->seq);
        v->dirty=2;
        rc=page_io(v,LOG+1,page,0);
        for(unsigned j=0;!rc&&j<q->count;j++){
            if(be32(q->data[j])==0xc03b3998){rc=IFS_FS_UNSUPPORTED;break;}
            rc=page_io(v,LOG+2+j,q->data[j],0);
        }
        clear(page,B);
        if(!rc)rc=page_io(v,LOG+2+q->count,page,0);
        if(!rc)rc=journal_flag(v,1);
        if(!rc)rc=barrier(v);
        if(!rc){journal_super(s,page,v->seq,1);rc=page_io(v,LOG,page,0);}
        if(!rc)rc=barrier(v);
        if(!rc){journal_header(page,2,v->seq);rc=page_io(v,LOG+2+q->count,page,0);}
        if(!rc)rc=barrier(v);
        if(!rc)rc=checkpoint(v,q);
        if(!rc)rc=publish_bits(v,s);
        if(!rc)v->dirty=0;
    }
    release(v,q);return rc;
}
