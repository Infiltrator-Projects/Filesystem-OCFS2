/* SPDX-License-Identifier: GPL-3.0-or-later */
static atomic_flag opening=ATOMIC_FLAG_INIT;
static int conflict(int writer)
{
    int busy=0;
    ifs_fs_session_lock_v2(&sessions.guard);
    for(IfsFsSessionLinkV2 *l=sessions.head;l;l=l->next){
        Volume *v=l->volume;
        if(writer||!(v->h->capabilities&IFS_FS_HOST_READ_ONLY)){busy=1;break;}
    }
    ifs_fs_session_unlock_v2(&sessions.guard);
    return busy;
}

static int open_native(Volume *v)
{
    State *s=reserve(v,sizeof(*s));if(!s)return IFS_FS_NO_MEMORY;
    v->state=s;int rc=geometry(v,s);if(rc)return rc;
    uint8_t p[B];rc=disk_block(v,2,p);if(rc)return rc;
    copy_bytes(s->uuid,p+336,16);copy_bytes(s->label,p+272,64);
    s->created=le32(p+56);s->gen=le32(p+96);
    if(!s->gen||s->label[63])return IFS_FS_UNSUPPORTED;
    build_sb(s,p);rc=page_io(v,2,p,1);if(rc)return rc;
    rc=read_log(v,s);if(rc)return rc;
    rc=decode(v,s);if(rc)return rc;
    v->blocks=s->end;v->gen=s->gen;v->features=8;v->first=3;
    v->root=ROOT;v->sys=SYS;v->allocated=reserve(v,(s->end+7)/8);
    if(!v->allocated)return IFS_FS_NO_MEMORY;
    return publish_bits(v,s);
}
static void dispose(Volume *v)
{
    destroy(v);
}
static Volume *new_volume(const IfsFsHostRuntimeV2 *h)
{
    Volume *v=h->allocate(h->context,sizeof(*v));if(!v)return NULL;
    clear_bytes(v,sizeof(*v));ifs_fs_session_copy_host_v2(&v->runtime,h);
    v->h=&v->runtime;return v;
}
static int mount_volume(const IfsFsHostRuntimeV2 *h,void **out,IfsFsVolumeInfoV2 *info)
{
    if(!out||!info||info->structure_bytes<sizeof(*info)||!ifs_fs_host_v2_valid(h))
        return IFS_FS_INVALID;
    *out=NULL;
    if(atomic_flag_test_and_set(&opening))return IFS_FS_BUSY;
    int writer=!(h->capabilities&IFS_FS_HOST_READ_ONLY);
    uint32_t variant;
    int rc=conflict(writer)?IFS_FS_BUSY:probe(h,&variant);
    if(!rc){
        uint8_t sb[512];rc=ifs_fs_host_read_bytes_v2(h,2u*B,sb,sizeof(sb));
        int local=!rc&&variant==12&&le64(sb+232)==ROOT&&le64(sb+240)==SYS&&le32(sb+224)==8;
        /* mkfs.ocfs2 may use exactly the same directory inode numbers.
         * Select the writer only if the journal extent also matches. */
        if(local){
            rc=ifs_fs_host_read_bytes_v2(h,(uint64_t)JOURNAL*B,sb,sizeof(sb));
            local=!rc&&le64(sb+80)==JOURNAL&&le32(sb+20)==JLEN&&le64(sb+216)==LOG;
        }
        if(!rc&&!local){
            rc=writer?IFS_FS_UNSUPPORTED:mount_foreign(h,out,info);
        }else if(!rc){
            Volume *v=new_volume(h);
            if(!v)rc=IFS_FS_NO_MEMORY;
            else{
                rc=open_native(v);
                if(!rc&&v->dirty&&!writer)rc=IFS_FS_BUSY;
                if(!rc)rc=volume_info(v,info);
                if(!rc)rc=ifs_fs_session_publish_v2(&sessions,&v->session,v,out);
                if(rc){
                    /* A kernel may rewrite the journal on a volume that
                     * retains the original superblock and inode numbers.
                     * Require a separate clean journal and allocation scan
                     * for a read. Never retry damage or an I/O failure. */
                    int retry=!writer&&rc==IFS_FS_UNSUPPORTED&&!v->dirty;
                    dispose(v);
                    if(retry)rc=mount_foreign(h,out,info);
                }
            }
        }
    }
    atomic_flag_clear(&opening);return rc;
}
static int format_volume(const IfsFsHostRuntimeV2 *h,uint32_t variant,const char *label,uint32_t flags)
{
    if(atomic_flag_test_and_set(&opening))return IFS_FS_BUSY;
    int rc=conflict(1)?IFS_FS_BUSY:format_impl(h,variant,label,flags);
    atomic_flag_clear(&opening);return rc;
}

static int check_impl(Volume *v,uint32_t flags,uint64_t *errors)
{
    if(!errors||flags)return IFS_FS_INVALID;
    *errors=0;
    if(!v->state)return IFS_FS_UNSUPPORTED;
    if(v->dirty){*errors=1;return IFS_FS_CORRUPT;}
    Volume *fresh=new_volume(v->h);if(!fresh)return IFS_FS_NO_MEMORY;
    int rc=open_native(fresh);
    if(!rc&&(fresh->seq!=v->seq||fresh->pos!=v->pos||fresh->dirty||
        !equal(fresh->state,v->state,sizeof(State))))rc=IFS_FS_CORRUPT;
    dispose(fresh);
    if(rc==IFS_FS_CORRUPT)*errors=1;
    return rc;
}
#define SESSION_CALL(name,args,call) static int name args{ \
    void *raw; int rc=ifs_fs_session_lookup_v2(&sessions,h,0,&raw); \
    if(rc)return rc; \
    Volume *v=raw;rc=(call);ifs_fs_session_return_v2(&sessions,&v->session);return rc;}
SESSION_CALL(check_volume,(void*h,uint32_t flags,uint64_t*n),check_impl(v,flags,n))

