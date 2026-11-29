/* SPDX-License-Identifier: GPL-3.0-or-later
 * Independent BFS qualification: only the public Common V2 interface is
 * invoked. The oracle below derives allocation and payloads from the SCO
 * on-disk format, not from provider implementation helpers.
 */
#include <infiltratr/filesystem_module_v2.h>
#include <infiltratr/filesystem_format_choices_v2.h>
#include <infiltratr/filesystem_media_v2.h>
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>

#define B 512u
#define SIZE (2u*1024u*1024u)
#define NF 12u
#define MAX 8192u
typedef struct {
    unsigned char image[SIZE], durable[SIZE];
    uint32_t sector;
    unsigned events,fail,reads,fail_read,writes;
} Disk;
static Disk disks[2];
static unsigned char original[SIZE], saved[SIZE];
static const IfsFsCoreOpsV2 *core;
static const IfsFsVolumeOpsV2 *vol;
static const IfsFsHandlesV2 *handles;
static const IfsFsMetadataOpsV2 *meta;
static const IfsFsAllocationOpsV2 *allocation;
static const IfsFsDefragOpsV2 *defrag;
static const IfsFsFormatProfileOpsV2 *profiles;
static const IfsFsFormatOptionsOpsV2 *options;
static const IfsFsVolumeNameOpsV2 *names;
static const IfsFsVolumeInodeOpsV2 *inodes;
static const IfsFsHandleAppendOpsV2 *append_ops;
static uint32_t u32(const unsigned char *p)
{ return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24; }
static uint32_t u16(const unsigned char *p){return p[0]|(uint32_t)p[1]<<8;}
static void p32(unsigned char *p,uint32_t n){for(unsigned i=0;i<4;i++)p[i]=(unsigned char)(n>>(8*i));}
static int read_at(void *ctx,uint64_t off,void *p,uint32_t n)
{
    Disk *d=ctx;
    assert(n&&n<=4096&&!(off%d->sector)&&!(n%d->sector)&&off<=SIZE&&n<=SIZE-off);
    if(++d->reads==d->fail_read)return -1;
    memcpy(p,d->image+off,n);return 0;
}
static int write_at(void *ctx,uint64_t off,const void *p,uint32_t n)
{
    Disk *d=ctx;
    assert(n&&n<=4096&&!(off%d->sector)&&!(n%d->sector)&&off<=SIZE&&n<=SIZE-off);
    if(++d->events==d->fail)return -1;
    ++d->writes;memcpy(d->image+off,p,n);return 0;
}
static int flush(void *ctx)
{
    Disk *d=ctx;if(++d->events==d->fail)return -1;
    memcpy(d->durable,d->image,SIZE);return 0;
}
static void *allocate(void *ctx,size_t n){(void)ctx;return malloc(n);}
static void release(void *ctx,void *p){(void)ctx;free(p);}
static IfsFsHostRuntimeV2 host(Disk *d)
{
    return (IfsFsHostRuntimeV2){.abi_version=2,.structure_bytes=sizeof(IfsFsHostRuntimeV2),
        .capabilities=IFS_FS_HOST_EXCLUSIVE|IFS_FS_HOST_DURABLE,.volume_bytes=SIZE,
        .logical_sector_bytes=d->sector,.physical_sector_bytes=d->sector,.maximum_transfer_bytes=4096,
        .context=d,.read_at=read_at,.write_at=write_at,.flush=flush,.allocate=allocate,.release=release};
}
static void *mount(IfsFsHostRuntimeV2 *h)
{
    IfsFsVolumeInfoV2 i={.structure_bytes=sizeof i};void *v=NULL;
    assert(core->mount(h,&v,&i)==IFS_FS_OK&&v&&i.block_bytes==B);return v;
}
static void fresh(Disk *d,uint32_t sector,const char *label)
{
    memset(d,0,sizeof *d);d->sector=sector;
    IfsFsHostRuntimeV2 h=host(d);
    assert(vol->format(&h,1,label,0)==IFS_FS_OK);
    uint32_t root=u32(d->image+B+4);
    assert(u32(d->image+B+8)==root+15u&&u32(d->image+B+12)==root*B+31u);
}
static int stat_size(void *v,const char *path,uint64_t *size)
{
    char name[32];IfsFsEntryV2 e={.structure_bytes=sizeof e,.name=name,.name_capacity=sizeof name};
    int rc=core->stat(v,path,&e);if(rc==IFS_FS_OK)*size=e.size_bytes;return rc;
}
/* The independently decoded root and inode table must agree with all
 * provider allocation pages, including the reserved tail after shrink. */
static void oracle(Disk *d,void *v)
{
    const unsigned char *a=d->image;
    assert(u32(a)==0x1badfaceu);
    /* Every successful transaction must leave canonical clean media. */
    for(unsigned i=12;i<=24;i+=4)assert(u32(a+i)==UINT32_MAX);
    for(unsigned i=40;i<B;i++)assert(!a[i]);
    uint32_t start=u32(a+4),end=u32(a+8)+1u;
    assert(start>=B+64&&start<end&&end<=SIZE&&!(end%B));
    unsigned char map[SIZE/B]={0};uint32_t refs[SIZE/B]={0};
    uint32_t first=(start+B-1)/B;
    for(uint32_t i=0;i<first;i++)map[i]=IFS_FS_SPACE_RESERVED;
    for(uint32_t i=end/B;i<SIZE/B;i++)map[i]=IFS_FS_SPACE_RESERVED;
    const unsigned char *root=a+B;
    uint32_t root_at=u32(root+4)*B,root_end=u32(root+12)+1u;
    assert(root_at>=first*B&&root_end<=end&&root_end>=root_at&&!( (root_end-root_at)%16u));
    for(uint32_t at=root_at;at<root_end;at+=16){
        uint32_t ino=u16(a+at);if(!ino)continue;
        assert(ino>=2&&B+(ino-2)*64<start&&ino<SIZE/B);++refs[ino];
    }
    uint64_t free_bytes=0;
    for(uint32_t at=B,ino=2;at<start;at+=64,ino++){
        const unsigned char *r=a+at;if(!u16(r)){assert(!refs[ino]);continue;}
        assert(u16(r)==ino&&u32(r+32)==refs[ino]&&refs[ino]);
        uint32_t lo=u32(r+4),hi=u32(r+8);
        if(!lo){assert(!hi);continue;}
        assert(lo>=first&&hi>=lo&&hi<end/B);
        for(uint32_t i=lo;i<=hi;i++){assert(!map[i]);map[i]=IFS_FS_SPACE_ALLOCATED;}
    }
    for(uint32_t i=first;i<end/B;i++)if(!map[i]){map[i]=IFS_FS_SPACE_FREE;free_bytes+=B;}
    IfsFsVolumeInfoV2 info={.structure_bytes=sizeof info};
    assert(vol->query(v,&info)==IFS_FS_OK&&info.free_bytes==free_bytes&&info.total_bytes==end-(uint64_t)first*B);
    uint64_t at=0,unknown=0;unsigned pages=0;
    while(1){
        IfsFsAllocationRangeV2 ranges[3]={{0}};uint32_t count=99,cap=1+pages++%3;uint64_t next=at;
        int rc=allocation->map(v,at,ranges,cap,&count);
        assert(ifs_fs_allocation_page_v2_valid(SIZE,at,rc,ranges,cap,count,&next,&unknown));
        if(rc==IFS_FS_END)break;
        for(uint32_t j=0;j<count;j++){
            const IfsFsAllocationRangeV2 *r=&ranges[j];
            for(uint64_t p=r->physical_offset;p<r->physical_offset+r->length;p+=B)
                assert(map[p/B]==r->state);
        }
        assert(next>at);at=next;
    }
    assert(at==SIZE&&!unknown);
    uint64_t errors=99;assert(vol->check(v,0,&errors)==IFS_FS_OK&&!errors);
}
static uint32_t rnd(uint32_t *s){uint32_t x=*s;x^=x<<13;x^=x>>17;x^=x<<5;return *s=x;}
typedef struct { unsigned char bytes[MAX];uint32_t length;int present; } Model;
static Model model[2][NF];
static void name(char *out,unsigned i){snprintf(out,16,"/F%02u",i);}
static void compare(void *v,unsigned d)
{
    unsigned char got[MAX];
    for(unsigned i=0;i<NF;i++){
        char path[16];name(path,i);Model *m=&model[d][i];uint64_t len=0;
        int rc=stat_size(v,path,&len);
        if(!m->present){assert(rc==IFS_FS_NOT_FOUND);continue;}
        assert(rc==IFS_FS_OK&&len==m->length);
        if(len){assert(core->read(v,path,0,got,(uint32_t)len)==IFS_FS_OK);assert(!memcmp(got,m->bytes,len));}
    }
}
static void sessions_run(unsigned steps,uint32_t seed)
{
    IfsFsHostRuntimeV2 h[2];void *v[2];memset(model,0,sizeof model);
    for(unsigned i=0;i<2;i++){fresh(&disks[i],i?4096:B,i?"SECOND":"FIRST");h[i]=host(&disks[i]);v[i]=mount(&h[i]);}
    assert(v[0]!=v[1]);
    unsigned char payload[1024];
    for(unsigned step=0;step<steps;step++){
        unsigned d=rnd(&seed)%2,i=rnd(&seed)%NF,op=rnd(&seed)%5;Model *m=&model[d][i];
        char path[16];name(path,i);
        if(!m->present){assert(core->create(v[d],path,IFS_FS_ENTRY_FILE)==IFS_FS_OK);m->present=1;}
        else if(op==0){assert(core->remove(v[d],path)==IFS_FS_OK);memset(m,0,sizeof *m);}
        else if(op==1){
            uint32_t size=rnd(&seed)%MAX;
            assert(core->truncate(v[d],path,size)==IFS_FS_OK);
            if(size>m->length)memset(m->bytes+m->length,0,size-m->length);
            m->length=size;
        }else{
            uint32_t n=1+rnd(&seed)%sizeof payload,off=rnd(&seed)%(MAX-n+1);
            for(uint32_t j=0;j<n;j++)payload[j]=(unsigned char)rnd(&seed);
            assert(core->write(v[d],path,off,payload,n)==IFS_FS_OK);
            if(off>m->length)memset(m->bytes+m->length,0,off-m->length);
            memcpy(m->bytes+off,payload,n);if(off+n>m->length)m->length=off+n;
        }
        if(step%25==0){for(unsigned k=0;k<2;k++){compare(v[k],k);oracle(&disks[k],v[k]);}}
        if(step%97==0){assert(core->unmount(v[d])==IFS_FS_OK);v[d]=mount(&h[d]);}
    }
    for(unsigned i=0;i<2;i++){
        compare(v[i],i);oracle(&disks[i],v[i]);assert(core->unmount(v[i])==IFS_FS_OK);
    }
    printf("PASS: %u deterministic operations, 512/4096-byte sectors, two isolated mounts, raw allocation and byte-model oracle\n",steps);
}
static void handles_and_metadata(void)
{
    fresh(&disks[0],B,"ONE");fresh(&disks[1],B,"TWO");
    IfsFsHostRuntimeV2 h=host(&disks[0]),other=host(&disks[1]);void *v=mount(&h),*w=mount(&other),*f=NULL;
    assert(handles->open(v,"/A",IFS_FS_OPEN_READ|IFS_FS_OPEN_WRITE|IFS_FS_OPEN_CREATE,&f)==IFS_FS_OK&&f);
    unsigned char a[777],b[900];memset(a,0x93,sizeof a);uint32_t n=0;
    assert(handles->pwrite(v,f,37,a,sizeof a,&n)==IFS_FS_OK&&n==sizeof a);
    assert(handles->pread(w,f,0,b,sizeof b,&n)!=IFS_FS_OK&&!n);
    assert(meta->hardlink(v,"/A","/B")==IFS_FS_OK);
    assert(core->rename(v,"/A","/C")==IFS_FS_OK);
    assert(core->remove(v,"/C")==IFS_FS_OK);
    assert(handles->pread(v,f,0,b,sizeof b,&n)==IFS_FS_OK&&n==sizeof a+37);
    for(unsigned i=0;i<37;i++)assert(!b[i]);
    assert(!memcmp(a,b+37,sizeof a));
    IfsFsMetadataV2 m={.structure_bytes=sizeof m,.mask=IFS_FS_METADATA_MODE|IFS_FS_METADATA_OWNER|IFS_FS_METADATA_GROUP,
        .mode=0100600,.owner=123,.group=456};
    assert(meta->set(v,"/B",&m)==IFS_FS_OK);
    memset(&m,0,sizeof m);m.structure_bytes=sizeof m;
    assert(meta->get(v,"/B",&m)==IFS_FS_OK&&m.mode==0100600&&m.owner==123&&m.group==456);
    assert(handles->sync(v,f,0)==IFS_FS_OK);
    assert(core->unmount(v)==IFS_FS_BUSY);
    assert(handles->close(v,f)==IFS_FS_OK);
    assert(handles->pread(v,f,0,b,sizeof b,&n)!=IFS_FS_OK&&!n);
    oracle(&disks[0],v);oracle(&disks[1],w);
    assert(core->unmount(v)==IFS_FS_OK&&core->unmount(w)==IFS_FS_OK);
    v=mount(&h);assert(meta->get(v,"/B",&m)==IFS_FS_OK&&m.owner==123);
    void *a1=NULL,*a2=NULL;IfsFsVolumeInfoV2 before_free={.structure_bytes=sizeof before_free},after_free=before_free;
    assert(handles->open(v,"/B",IFS_FS_OPEN_READ|IFS_FS_OPEN_WRITE,&a1)==0);
    assert(handles->open(v,"/B",IFS_FS_OPEN_READ,&a2)==0);
    assert(vol->query(v,&before_free)==0);
    assert(core->remove(v,"/B")==0);
    uint64_t missing=0;assert(stat_size(v,"/B",&missing)==IFS_FS_NOT_FOUND);
    assert(vol->query(v,&after_free)==0&&after_free.free_bytes==before_free.free_bytes);
    assert(handles->pread(v,a2,37,b,sizeof a,&n)==0&&n==sizeof a&&!memcmp(a,b,sizeof a));
    assert(handles->pwrite(v,a1,37,a,sizeof a,&n)==0&&n==sizeof a);
    assert(core->create(v,"/B",1)==0);
    assert(handles->close(v,a1)==0);
    assert(handles->pread(v,a2,37,b,sizeof a,&n)==0&&n==sizeof a&&!memcmp(a,b,sizeof a));
    assert(handles->close(v,a2)==0);
    assert(vol->query(v,&after_free)==0&&after_free.free_bytes>before_free.free_bytes);
    assert(stat_size(v,"/B",&missing)==0&&!missing);
    assert(core->remove(v,"/B")==0);oracle(&disks[0],v);assert(core->unmount(v)==0);
    /* Historical inode mode bits may be garbage; vnode type controls kind. */
    fresh(&disks[0],B,"MODE");h=host(&disks[0]);v=mount(&h);
    assert(core->create(v,"/MODE",1)==IFS_FS_OK&&core->unmount(v)==IFS_FS_OK);
    p32(disks[0].image+B+64+20,0xf0f0f1a4u);
    v=mount(&h);m.structure_bytes=sizeof m;
    assert(meta->get(v,"/MODE",&m)==IFS_FS_OK&&m.mode==(0100000u|0644u));
    assert(core->unmount(v)==IFS_FS_OK);
    puts("PASS: handles, stale/cross-volume tokens, hard links, metadata, rename, busy unmount and persistence");
}
/* A crash may leave the complete pre-transaction or post-transaction
 * namespace, never a torn payload. Volatile bytes are discarded on reboot. */
static int mutation(void *v,unsigned op,const unsigned char *data)
{
    switch(op){
    case 0:return core->write(v,"/A",19,data,1000);
    case 1:return core->create(v,"/NEW",IFS_FS_ENTRY_FILE);
    case 2:return core->rename(v,"/A","/NEW");
    case 3:return meta->hardlink(v,"/A","/NEW");
    case 4:return core->truncate(v,"/A",37);
    case 5:return core->remove(v,"/A");
    case 6:return vol->set_label(v,"AFTER");
    default:return vol->resize(v,SIZE/2,0);
    }
}
static void outcome(void *v,unsigned op,const unsigned char *before,const unsigned char *after)
{
    unsigned char got[1536];uint64_t a=0,b=0;
    int ra=stat_size(v,"/A",&a),rb=stat_size(v,"/NEW",&b);
    if(op==2){assert((ra==IFS_FS_OK&&rb==IFS_FS_NOT_FOUND)||(ra==IFS_FS_NOT_FOUND&&rb==IFS_FS_OK));}
    else if(op==5){assert(ra==IFS_FS_OK||ra==IFS_FS_NOT_FOUND);assert(rb==IFS_FS_NOT_FOUND);}
    else {assert(ra==IFS_FS_OK);if(op==1||op==3)assert(rb==IFS_FS_OK||rb==IFS_FS_NOT_FOUND);else assert(rb==IFS_FS_NOT_FOUND);}
    if(ra==IFS_FS_OK){
        assert(a==1536||(op==4&&a==37));assert(core->read(v,"/A",0,got,(uint32_t)a)==IFS_FS_OK);
        assert(!memcmp(got,before,a)||(op==0&&!memcmp(got,after,a)));
    }
    if(rb==IFS_FS_OK){assert(b==(op==1?0u:1536u));if(b){assert(core->read(v,"/NEW",0,got,(uint32_t)b)==IFS_FS_OK&&!memcmp(got,before,b));}}
    char label[8];uint32_t n=0;assert(vol->label(v,label,sizeof label,&n)==IFS_FS_OK);
    assert(!strcmp(label,"BEFORE")||(op==6&&!strcmp(label,"AFTER")));
    IfsFsVolumeInfoV2 i={.structure_bytes=sizeof i};assert(vol->query(v,&i)==IFS_FS_OK);
    /* VOLUME capacity counts usable filesystem blocks, not the reserved inode table. */
    uint32_t start=u32(disks[0].image+4),prefix=((start+B-1)/B)*B;
    assert(i.total_bytes==SIZE-prefix||(op==7&&i.total_bytes==SIZE/2-prefix));
}
static void crashes(void)
{
    unsigned total=0;unsigned char before[1536],after[1536],patch[1000];
    for(unsigned i=0;i<sizeof before;i++)before[i]=(unsigned char)(i*31u+i/17u);
    memset(patch,0x5d,sizeof patch);memcpy(after,before,sizeof before);memcpy(after+19,patch,sizeof patch);
    for(unsigned sector=B;sector<=4096;sector*=8){
        Disk *d=&disks[0];fresh(d,sector,"BEFORE");IfsFsHostRuntimeV2 h=host(d);void *v=mount(&h);
        assert(core->create(v,"/A",1)==IFS_FS_OK&&core->write(v,"/A",0,before,sizeof before)==IFS_FS_OK);
        assert(core->unmount(v)==IFS_FS_OK);memcpy(original,d->durable,SIZE);
        for(unsigned op=0;op<8;op++){
            memcpy(d->image,original,SIZE);memcpy(d->durable,original,SIZE);d->fail=0;v=mount(&h);
            d->events=0;assert(mutation(v,op,patch)==IFS_FS_OK);unsigned limit=d->events;
            assert(limit>0);assert(core->unmount(v)==IFS_FS_OK);
            for(unsigned fault=1;fault<=limit;fault++){
                memcpy(d->image,original,SIZE);memcpy(d->durable,original,SIZE);
                d->fail=0;v=mount(&h);d->events=0;d->fail=fault;
                assert(mutation(v,op,patch)!=IFS_FS_OK);assert(core->unmount(v)==IFS_FS_OK);
                memcpy(d->image,d->durable,SIZE);d->fail=0;
                /* Even interrupted ordinary mutations may not borrow native
                 * sanity words or superblock padding. */
                for(unsigned k=12;k<=24;k+=4)assert(u32(d->image+k)==UINT32_MAX);
                for(unsigned k=40;k<B;k++)assert(!d->image[k]);
                v=mount(&h);outcome(v,op,before,after);oracle(d,v);
                assert(core->unmount(v)==IFS_FS_OK);++total;
            }
        }
    }
    printf("PASS: %u individual write/flush fault points across eight mutation classes and two sector sizes\n",total);
}
static void corruption_and_access(void)
{
    Disk *d=&disks[0];fresh(d,B,"TEST");IfsFsHostRuntimeV2 h=host(d);void *v=mount(&h);
    unsigned char data[512]={1};assert(core->create(v,"/A",1)==0&&core->write(v,"/A",0,data,sizeof data)==0);
    assert(core->create(v,"/B",1)==0&&core->write(v,"/B",0,data,sizeof data)==0);
    assert(core->unmount(v)==0);memcpy(original,d->image,SIZE);
    for(unsigned k=0;k<6;k++){
        memcpy(d->image,original,SIZE);
        uint32_t root=u32(d->image+B+4)*B;
        switch(k){
        case 0:p32(d->image+8,UINT32_MAX);break;
        case 1:p32(d->image+B+64+32,99);break;
        case 2:p32(d->image+B+128+4,u32(d->image+B+64+4));p32(d->image+B+128+8,u32(d->image+B+64+8));p32(d->image+B+128+12,u32(d->image+B+64+12));break;
        case 3:d->image[root+2]='x';break;
        case 4:d->image[B+64]=0xff;break;
        default:p32(d->image+B+64+8,UINT32_MAX);break;
        }
        memcpy(saved,d->image,SIZE);unsigned writes=d->writes;
        IfsFsVolumeInfoV2 i={.structure_bytes=sizeof i};void *bad=NULL;
        assert(core->mount(&h,&bad,&i)==IFS_FS_CORRUPT&&!bad);
        assert(d->writes==writes&&!memcmp(saved,d->image,SIZE));
    }
    memcpy(d->image,original,SIZE);h.capabilities=IFS_FS_HOST_READ_ONLY;h.write_at=NULL;h.flush=NULL;
    v=mount(&h);assert(core->create(v,"/NO",1)==IFS_FS_ACCESS);
    assert(core->write(v,"/A",0,data,1)==IFS_FS_ACCESS);
    assert(vol->resize(v,SIZE/2,0)==IFS_FS_ACCESS);
    assert(vol->set_label(v,"NO")==IFS_FS_ACCESS);
    d->fail_read=d->reads+1;assert(core->read(v,"/A",0,data,1)==IFS_FS_IO_ERROR);
    d->fail_read=0;assert(core->unmount(v)==0&&!memcmp(original,d->image,SIZE));
    puts("PASS: six independent structural corruptions, read-only immutability and injected read error");
}

/* Construct interrupted SCO compaction states using an independent raw
 * media model, including backup-only and final-inode-published states. */
static void native_compaction(void)
{
    Disk *d=&disks[0];unsigned char bytes[6144],out[6144];
    for(unsigned i=0;i<sizeof bytes;i++)bytes[i]=(unsigned char)(i*19u+i/31u);
    fresh(d,B,"SCO");IfsFsHostRuntimeV2 h=host(d);void *v=mount(&h);
    assert(core->create(v,"/HOLE",1)==0&&core->truncate(v,"/HOLE",1024)==0);
    assert(core->create(v,"/FILE",1)==0&&core->write(v,"/FILE",0,bytes,sizeof bytes)==0);
    assert(core->remove(v,"/HOLE")==0&&core->unmount(v)==0);
    memcpy(original,d->image,SIZE);
    uint32_t src=u32(original+B+128+4),dst=src-2;
    assert(src>2&&u32(original+B+128+8)==src+11);
    for(unsigned phase=0;phase<4;phase++){
        memcpy(d->image,original,SIZE);unsigned copied=phase==3?12:4;
        memmove(d->image+dst*B,original+src*B,copied*B);
        uint32_t cursor=phase==3?10:2;
        p32(d->image+12,phase==1?UINT32_MAX:src+cursor);
        p32(d->image+16,phase==1?UINT32_MAX:dst+cursor);
        p32(d->image+20,src+cursor);p32(d->image+24,dst+cursor);
        if(phase==2){/* Last block is a valid restart point. */
            memmove(d->image+dst*B,original+src*B,11*B);
            p32(d->image+12,src+11);p32(d->image+16,dst+11);
            p32(d->image+20,src+11);p32(d->image+24,dst+11);
        }
        if(phase==3){
            p32(d->image+B+128+4,dst);p32(d->image+B+128+8,dst+11);
            p32(d->image+B+128+12,(dst+12)*B-1);
        }
        memcpy(d->durable,d->image,SIZE);
        IfsFsHostRuntimeV2 ro=h;ro.capabilities=IFS_FS_HOST_READ_ONLY;ro.write_at=NULL;ro.flush=NULL;
        IfsFsVolumeInfoV2 info={.structure_bytes=sizeof info};void *bad=NULL;
        assert(core->mount(&ro,&bad,&info)==IFS_FS_ACCESS&&!bad);
        v=mount(&h);assert(core->read(v,"/FILE",0,out,sizeof out)==0&&!memcmp(out,bytes,sizeof out));
        assert(u32(d->image+B+128+4)==dst);oracle(d,v);assert(core->unmount(v)==0);
    }
    /* Independently interrupt each durable write or flush of a native move. */
    memcpy(d->image,original,SIZE);memcpy(d->durable,original,SIZE);v=mount(&h);
    void *p=NULL;uint64_t moved;assert(defrag->plan(v,"/",0,&p)==0);
    d->events=0;assert(defrag->execute(v,p,&moved)==0&&moved);
    unsigned limit=d->events;defrag->release_plan(v,p);assert(core->unmount(v)==0);
    for(unsigned i=1;i<=limit;i++){
        memcpy(d->image,original,SIZE);memcpy(d->durable,original,SIZE);d->fail=0;v=mount(&h);
        assert(defrag->plan(v,"/",0,&p)==0);d->events=0;d->fail=i;
        assert(defrag->execute(v,p,&moved)!=0);defrag->release_plan(v,p);assert(core->unmount(v)==0);
        memcpy(d->image,d->durable,SIZE);d->fail=0;v=mount(&h);
        assert(core->read(v,"/FILE",0,out,sizeof out)==0&&!memcmp(out,bytes,sizeof out));
        oracle(d,v);assert(core->unmount(v)==0);
    }
    printf("PASS: four SCO sanity-word states and %u native compaction write/flush failures\n",limit);
}


/* Real foreign padding is opaque, even when it resembles a retired
 * signature. No provider mutation may change it. */
static void foreign_padding(void)
{
    Disk *d=&disks[0];fresh(d,B,"OPAQUE");
    for(unsigned k=40;k<B;k++)d->image[k]=(unsigned char)(k*71u+3u);
    memcpy(d->image+64,"IFSBFS2",7);memcpy(d->durable,d->image,SIZE);
    unsigned char padding[B-40];memcpy(padding,d->image+40,sizeof padding);
    IfsFsHostRuntimeV2 h=host(d);void *v=mount(&h);
    assert(core->create(v,"/X",1)==0&&core->truncate(v,"/X",900)==0);
    assert(meta->hardlink(v,"/X","/Y")==0&&core->rename(v,"/Y","/Z")==0);
    assert(core->remove(v,"/X")==0&&vol->set_label(v,"OTHER")==0);
    assert(vol->resize(v,SIZE/2,0)==0&&core->unmount(v)==0);
    assert(!memcmp(padding,d->image+40,sizeof padding));
    for(unsigned k=12;k<=24;k+=4)assert(u32(d->image+k)==UINT32_MAX);
    v=mount(&h);uint64_t len=0;assert(stat_size(v,"/Z",&len)==0&&len==900);
    assert(core->unmount(v)==0&&!memcmp(padding,d->image+40,sizeof padding));
    puts("PASS: opaque foreign superblock padding preserved across all mutations");
}


/* Test-only file-image exchange utility. All filesystem operations go
 * through Common V2; Linux independently reads/writes the resulting image. */
static void image_exchange(int argc,char **argv)
{
    assert(argc==5||argc==7);Disk *d=&disks[0];memset(d,0,sizeof *d);d->sector=B;
    const char *image=argv[3],*op=argv[4];FILE *fp=fopen(image,"rb");assert(fp);
    assert(fread(d->image,1,SIZE,fp)==SIZE&&fgetc(fp)==EOF);assert(fclose(fp)==0);
    memcpy(d->durable,d->image,SIZE);IfsFsHostRuntimeV2 h=host(d);
    if(!strcmp(op,"format")){
        assert(argc==5);assert(vol->format(&h,1,"NATIVE",0)==0);
    }else{
        void *v=mount(&h);
        if(!strcmp(op,"put")){
            assert(argc==7);unsigned char data[65536];fp=fopen(argv[6],"rb");assert(fp);
            size_t n=fread(data,1,sizeof data,fp);assert(!ferror(fp)&&fgetc(fp)==EOF);assert(fclose(fp)==0);
            uint64_t len=0;int rc=stat_size(v,argv[5],&len);
            if(rc==IFS_FS_NOT_FOUND)assert(core->create(v,argv[5],1)==0);
            else assert(rc==0);
            assert(core->truncate(v,argv[5],0)==0);
            if(n)assert(core->write(v,argv[5],0,data,(uint32_t)n)==0);
        }else if(!strcmp(op,"get")){
            assert(argc==7);uint64_t n=0;unsigned char data[65536];
            assert(stat_size(v,argv[5],&n)==0&&n<=sizeof data);
            if(n)assert(core->read(v,argv[5],0,data,(uint32_t)n)==0);
            fp=fopen(argv[6],"wb");assert(fp&&fwrite(data,1,(size_t)n,fp)==n&&fclose(fp)==0);
        }else if(!strcmp(op,"check")){
            assert(argc==5);uint64_t errors=0;assert(vol->check(v,0,&errors)==0&&!errors);
        }else assert(0);
        assert(core->unmount(v)==0);
    }
    for(unsigned i=12;i<=24;i+=4)assert(u32(d->image+i)==UINT32_MAX);
    if(strcmp(op,"get")&&strcmp(op,"check")){
        fp=fopen(image,"wb");assert(fp&&fwrite(d->image,1,SIZE,fp)==SIZE&&fclose(fp)==0);
    }
    printf("PASS: native image exchange %s %s\n",op,image);
}


/* Native allocation must succeed when free blocks exist only in smaller
 * holes, and native overwrite must work without a spare copy extent. */
static void automatic_compaction(void)
{
    Disk *d=&disks[0];static unsigned char payload[700*B],got[700*B];
    fresh(d,B,"AUTO");IfsFsHostRuntimeV2 h=host(d);void *v=mount(&h);
    for(unsigned i=0;i<8;i++){
        char path[16];name(path,i);memset(payload,(int)(i+1),450*B);
        assert(core->create(v,path,1)==0&&core->write(v,path,0,payload,450*B)==0);
    }
    for(unsigned i=1;i<=5;i+=2){char path[16];name(path,i);assert(core->remove(v,path)==0);}
    memset(payload,0x9a,sizeof payload);
    assert(core->create(v,"/BIG",1)==0&&core->write(v,"/BIG",0,payload,sizeof payload)==0);
    assert(core->read(v,"/BIG",0,got,sizeof got)==0&&!memcmp(payload,got,sizeof got));
    for(unsigned i=0;i<8;i++){
        if(i==1||i==3||i==5)continue;
        char path[16];name(path,i);assert(core->read(v,path,0,got,450*B)==0);
        for(unsigned j=0;j<450*B;j++)assert(got[j]==i+1);
    }
    oracle(d,v);assert(core->unmount(v)==0);
    fresh(d,B,"DELETE");h=host(d);v=mount(&h);
    assert(core->create(v,"/LARGE",1)==0&&core->truncate(v,"/LARGE",500*B)==0);
    memset(payload,0x66,10*B);
    assert(core->create(v,"/SMALL",1)==0&&core->write(v,"/SMALL",0,payload,10*B)==0);
    IfsFsExtentV2 large={0},small={0};uint32_t n=0;
    assert(defrag->map(v,"/LARGE",0,&large,1,&n)==0&&n==1);
    assert(core->remove(v,"/LARGE")==0);
    assert(defrag->map(v,"/SMALL",0,&small,1,&n)==0&&n==1&&large.physical_offset==small.physical_offset);
    assert(core->read(v,"/SMALL",0,got,10*B)==0&&!memcmp(payload,got,10*B));
    oracle(d,v);assert(core->unmount(v)==0);
    fresh(d,B,"FULL");h=host(d);v=mount(&h);
    IfsFsVolumeInfoV2 info={.structure_bytes=sizeof info};assert(vol->query(v,&info)==0);
    assert(core->create(v,"/FULL",1)==0&&core->truncate(v,"/FULL",info.free_bytes)==0);
    assert(vol->query(v,&info)==0&&!info.free_bytes);
    memset(payload,0x3b,700);
    assert(core->write(v,"/FULL",17,payload,700)==0);
    assert(core->read(v,"/FULL",17,got,700)==0&&!memcmp(payload,got,700));
    oracle(d,v);assert(core->unmount(v)==0);
    puts("PASS: automatic fragmented-space compaction, native deletion heuristic, full-volume overwrite");
}


static uint64_t clock_value;
static uint64_t test_clock(void *ctx){(void)ctx;return clock_value;}
static void timestamps_and_orphans(void)
{
    Disk *d=&disks[0];fresh(d,B,"CLOCK");
    IfsFsHostRuntimeV2 h=host(d);h.capabilities|=IFS_FS_HOST_CLOCK;
    h.realtime_ns=test_clock;h.monotonic_ns=test_clock;
    clock_value=UINT64_C(1000)*1000000000u;
    void *v=mount(&h);assert(core->create(v,"/A",1)==0);
    IfsFsMetadataV2 m={.structure_bytes=sizeof m};
    assert(meta->get(v,"/A",&m)==0&&m.accessed_ns==(int64_t)clock_value&&m.modified_ns==(int64_t)clock_value&&m.changed_ns==(int64_t)clock_value);
    assert(meta->get(v,"/",&m)==0&&m.modified_ns==(int64_t)clock_value);
    clock_value+=1000000000u;unsigned char data[513];memset(data,0x35,sizeof data);
    assert(core->write(v,"/A",0,data,sizeof data)==0);
    assert(meta->get(v,"/A",&m)==0&&m.modified_ns==(int64_t)clock_value&&m.changed_ns==(int64_t)clock_value);
    clock_value+=1000000000u;
    assert(core->read(v,"/A",0,data,sizeof data)==0);
    assert(meta->get(v,"/A",&m)==0&&m.accessed_ns==(int64_t)clock_value&&m.modified_ns==(int64_t)(clock_value-1000000000u));
    clock_value+=1000000000u;
    assert(meta->hardlink(v,"/A","/B")==0&&core->rename(v,"/B","/C")==0);
    assert(meta->get(v,"/",&m)==0&&m.modified_ns==(int64_t)clock_value);
    assert(meta->get(v,"/A",&m)==0&&m.changed_ns==(int64_t)clock_value);
    assert(core->remove(v,"/C")==0&&core->unmount(v)==0);
    /* Reconstruct a crashed native open-but-unlinked file from raw media.
     * A reboot has no surviving handles; reclaim its extent and inode. */
    uint32_t root=u32(d->image+B+4)*B,slot=0;
    for(unsigned k=2;k<u32(d->image+B+12)/16;k++){
        if(k>=512)break;
        if(u16(d->image+root+k*16)==3){slot=k;break;}
    }
    assert(slot);memset(d->image+root+slot*16,0,16);p32(d->image+B+64+32,0);
    memcpy(d->durable,d->image,SIZE);
    v=mount(&h);uint64_t len=0;assert(stat_size(v,"/A",&len)==IFS_FS_NOT_FOUND);
    assert(!u16(d->image+B+64));oracle(d,v);assert(core->unmount(v)==0);
    puts("PASS: native timestamps, directory updates and reboot reclamation of zero-link inodes");
}


/* Configurable native inode geometry, exact independent six-byte name
 * and label, inode exhaustion, slot reuse, and a maximum-size volume.
 * The large device uses ordinary memory, not a private FS implementation. */
typedef struct { unsigned char *bytes; uint64_t capacity; unsigned writes; } LargeDisk;
static int large_read(void *ctx,uint64_t off,void *p,uint32_t n)
{
    LargeDisk *d=ctx;assert(n&&!(off%B)&&!(n%B)&&off<=d->capacity&&n<=d->capacity-off);
    memcpy(p,d->bytes+off,n);return 0;
}
static int large_write(void *ctx,uint64_t off,const void *p,uint32_t n)
{
    LargeDisk *d=ctx;assert(n&&!(off%B)&&!(n%B)&&off<=d->capacity&&n<=d->capacity-off);
    memcpy(d->bytes+off,p,n);++d->writes;return 0;
}
static int large_flush(void *ctx){(void)ctx;return 0;}
static void format_options_and_limits(void)
{
    IfsFsFormatChoiceV2 choice={.structure_bytes=sizeof choice};
    assert(options->choices.get_choice(0,&choice)==0&&ifs_fs_format_choice_v2_valid(&choice));
    assert(options->choices.get_choice(1,&choice)==IFS_FS_END);
    Disk *d=&disks[0];memset(d,0,sizeof *d);d->sector=B;IfsFsHostRuntimeV2 h=host(d);
    IfsFsFormatRequestV2 req={.structure_bytes=sizeof req,.variant=1,.inode_count=65,.label="VOLUME",.filesystem_name="SYSBFS"};
    unsigned writes=d->writes;req.inode_count=513;
    assert(options->format_options(&h,&req)==IFS_FS_INVALID&&d->writes==writes);
    req.inode_count=65;req.filesystem_name="TOOLONG";
    assert(options->format_options(&h,&req)==IFS_FS_INVALID&&d->writes==writes);
    req.filesystem_name="SYSBFS";
    assert(options->format_options(&h,&req)==0);
    assert(u32(d->image+4)==B+65*64&&!memcmp(d->image+28,"SYSBFSVOLUME",12));
    void *v=mount(&h);
    for(unsigned i=0;i<64;i++){char path[16];name(path,i);assert(core->create(v,path,1)==0);}
    assert(core->create(v,"/NOINODE",1)==IFS_FS_NO_SPACE);
    assert(core->remove(v,"/F05")==0&&core->create(v,"/REUSED",1)==0);
    assert(core->create(v,"/NOINODE",1)==IFS_FS_NO_SPACE);
    oracle(d,v);assert(core->unmount(v)==0);
    req.inode_count=1;assert(options->format_options(&h,&req)==0);
    assert(u32(d->image+4)==B+64);v=mount(&h);
    assert(core->create(v,"/NOINODE",1)==IFS_FS_NO_SPACE);oracle(d,v);assert(core->unmount(v)==0);
    req.inode_count=512;assert(options->format_options(&h,&req)==0);v=mount(&h);
    for(unsigned i=0;i<510;i++){char path[16];name(path,i);assert(core->create(v,path,1)==0);}
    assert(core->create(v,"/NOSLOT",1)==IFS_FS_NO_SPACE);
    assert(core->remove(v,"/F05")==0&&core->create(v,"/REUSED",1)==0);
    oracle(d,v);assert(core->unmount(v)==0);
    LargeDisk big={.capacity=UINT64_C(128)*1024*1024};big.bytes=calloc(1,(size_t)big.capacity);assert(big.bytes);
    IfsFsHostRuntimeV2 lh={.abi_version=2,.structure_bytes=sizeof lh,.capabilities=IFS_FS_HOST_EXCLUSIVE|IFS_FS_HOST_DURABLE,
        .volume_bytes=big.capacity,.logical_sector_bytes=B,.physical_sector_bytes=B,.maximum_transfer_bytes=4096,
        .context=&big,.read_at=large_read,.write_at=large_write,.flush=large_flush,.allocate=allocate,.release=release};
    IfsFsHostRuntimeV2 too=lh;too.volume_bytes+=B;
    assert(vol->format(&too,1,"LIMIT",0)==IFS_FS_UNSUPPORTED&&!big.writes);
    assert(vol->format(&lh,1,"LIMIT",0)==0);
    v=mount(&lh);IfsFsVolumeInfoV2 info={.structure_bytes=sizeof info};assert(vol->query(v,&info)==0);
    uint64_t capacity=info.free_bytes;assert(capacity>127u*1024u*1024u);
    assert(core->create(v,"/MAX",1)==0&&core->truncate(v,"/MAX",capacity)==0);
    assert(vol->query(v,&info)==0&&!info.free_bytes);
    unsigned char mark[513],got[513];memset(mark,0xac,sizeof mark);
    assert(core->write(v,"/MAX",capacity-sizeof mark,mark,sizeof mark)==0);
    assert(core->read(v,"/MAX",capacity-sizeof got,got,sizeof got)==0&&!memcmp(mark,got,sizeof mark));
    assert(core->truncate(v,"/MAX",capacity+1)==IFS_FS_NO_SPACE);
    assert(vol->resize(v,big.capacity-B,0)==IFS_FS_NO_SPACE);
    uint64_t errors=0;assert(vol->check(v,0,&errors)==0&&!errors);
    assert(core->unmount(v)==0);v=mount(&lh);
    assert(core->read(v,"/MAX",capacity-sizeof got,got,sizeof got)==0&&!memcmp(mark,got,sizeof mark));
    assert(core->remove(v,"/MAX")==0&&vol->resize(v,big.capacity-B,0)==0);
    assert(vol->resize(v,big.capacity,0)==0&&vol->query(v,&info)==0&&info.free_bytes==capacity);
    assert(core->unmount(v)==0);free(big.bytes);
    puts("PASS: configurable inode count/name, inode/directory exhaustion and native 128 MiB capacity");
}


static void native_names_and_replace(void)
{
    Disk *d=&disks[0];fresh(d,B,"LABEL");IfsFsHostRuntimeV2 h=host(d);
    h.capabilities|=IFS_FS_HOST_CLOCK;h.realtime_ns=test_clock;h.monotonic_ns=test_clock;
    void *v=mount(&h);char namebuf[7];uint32_t len=0;
    assert(names->get_name(v,namebuf,sizeof namebuf,&len)==0&&len==3&&!strcmp(namebuf,"BFS"));
    assert(names->set_name(v,"SYS123")==0);
    assert(names->get_name(v,namebuf,sizeof namebuf,&len)==0&&len==6&&!strcmp(namebuf,"SYS123"));
    assert(vol->label(v,namebuf,sizeof namebuf,&len)==0&&!strcmp(namebuf,"LABEL"));
    unsigned writes=d->writes;assert(names->set_name(v,"TOOLONG")==IFS_FS_INVALID&&d->writes==writes);
    unsigned char a[513],b[777],got[777];memset(a,0xa5,sizeof a);memset(b,0x56,sizeof b);
    assert(core->create(v,"/A",1)==0&&core->write(v,"/A",0,a,sizeof a)==0);
    assert(core->create(v,"/B",1)==0&&core->write(v,"/B",0,b,sizeof b)==0);
    void *old=NULL;assert(handles->open(v,"/B",IFS_FS_OPEN_READ,&old)==0);
    assert(core->rename(v,"/MISSING","/B")==IFS_FS_NOT_FOUND);
    assert(core->rename(v,"/A","/B")==0);
    uint64_t n=0;assert(stat_size(v,"/A",&n)==IFS_FS_NOT_FOUND);
    assert(core->read(v,"/B",0,got,sizeof a)==0&&!memcmp(got,a,sizeof a));
    uint32_t count=0;assert(handles->pread(v,old,0,got,sizeof b,&count)==0&&count==sizeof b&&!memcmp(got,b,sizeof b));
    assert(handles->close(v,old)==0);
    assert(meta->hardlink(v,"/B","/C")==0&&core->rename(v,"/B","/C")==0);
    assert(stat_size(v,"/B",&n)==0&&n==sizeof a);
    assert(stat_size(v,"/C",&n)==0&&n==sizeof a);
    clock_value+=1000000000u;
    IfsFsEntryV2 e={.structure_bytes=sizeof e,.name=namebuf,.name_capacity=sizeof namebuf};
    assert(core->directory_entry(v,"/",0,&e)==0);
    IfsFsMetadataV2 m={.structure_bytes=sizeof m};
    assert(meta->get(v,"/",&m)==0&&m.accessed_ns==(int64_t)clock_value);
    oracle(d,v);assert(core->unmount(v)==0);
    v=mount(&h);assert(names->get_name(v,namebuf,sizeof namebuf,&len)==0&&!strcmp(namebuf,"SYS123"));
    assert(core->unmount(v)==0);
    puts("PASS: independent native name, replacement rename and directory access time");
}


static void growth_intelligence(void)
{
    Disk *d=&disks[0];fresh(d,B,"SMART");IfsFsHostRuntimeV2 h=host(d);void *v=mount(&h);
    assert(u32(d->image+4)==B+(SIZE/B/100u)*64u);
    static unsigned char data[140*B],got[140*B];
    memset(data,0x62,sizeof data);
    assert(core->create(v,"/FILL",1)==0);
    IfsFsVolumeInfoV2 info={.structure_bytes=sizeof info};assert(vol->query(v,&info)==0);
    assert(core->truncate(v,"/FILL",info.free_bytes-260*B)==0);
    assert(core->create(v,"/A",1)==0&&core->write(v,"/A",0,data,60*B)==0);
    assert(core->create(v,"/B",1)==0&&core->truncate(v,"/B",100*B)==0);
    assert(vol->query(v,&info)==0&&info.free_bytes==100*B);
    assert(core->unmount(v)==0);
    memcpy(original,d->durable,SIZE);v=mount(&h);
    memset(data+60*B,0x91,80*B);
    d->events=0;
    assert(core->write(v,"/A",60*B,data+60*B,80*B)==0);
    unsigned limit=d->events;
    assert(core->read(v,"/A",0,got,sizeof got)==0&&!memcmp(data,got,sizeof got));
    memset(got,1,100*B);assert(core->read(v,"/B",0,got,100*B)==0);
    for(unsigned i=0;i<100*B;i++)assert(!got[i]);
    assert(vol->query(v,&info)==0&&info.free_bytes==20*B);
    oracle(d,v);assert(core->unmount(v)==0);
    /* Reboot after each failure in this multi-stage algorithm, including
     * disjoint copying, overlapping native compaction and final extension.
     * Old or fully published new length is acceptable, but every byte
     * already visible in A and B must survive. */
    for(unsigned fault=1;fault<=limit;fault++){
        memcpy(d->image,original,SIZE);memcpy(d->durable,original,SIZE);
        d->fail=0;v=mount(&h);d->events=0;d->fail=fault;
        assert(core->write(v,"/A",60*B,data+60*B,80*B)!=0);
        assert(core->unmount(v)==0);memcpy(d->image,d->durable,SIZE);
        d->fail=0;v=mount(&h);
        uint64_t size=0;
        assert(stat_size(v,"/A",&size)==0&&(size==60*B||size==140*B));
        assert(core->read(v,"/A",0,got,(uint32_t)size)==0&&!memcmp(data,got,(size_t)size));
        assert(core->read(v,"/B",0,got,100*B)==0);
        for(unsigned k=0;k<100*B;k++)assert(!got[k]);
        assert(vol->query(v,&info)==0&&info.free_bytes==(size==60*B?100*B:20*B));
        oracle(d,v);assert(core->unmount(v)==0);
    }
    printf("PASS: %u individual interruption points in two-stage growth relocation\n",limit);
    fresh(d,B,"TRUNC");h=host(d);v=mount(&h);
    assert(core->create(v,"/LARGE",1)==0&&core->truncate(v,"/LARGE",500*B)==0);
    assert(core->create(v,"/SMALL",1)==0&&core->truncate(v,"/SMALL",10*B)==0);
    IfsFsExtentV2 before={0},after={0};uint32_t count=0;
    assert(defrag->map(v,"/LARGE",0,&before,1,&count)==0);
    assert(core->truncate(v,"/LARGE",0)==0);
    assert(defrag->map(v,"/SMALL",0,&after,1,&count)==0&&before.physical_offset==after.physical_offset);
    oracle(d,v);assert(core->unmount(v)==0);
    puts("PASS: two-stage growth relocation, adaptive inode geometry and truncate-triggered compaction");
}


static void cached_accounting(void)
{
    Disk *d=&disks[0];fresh(d,B,"CACHE");IfsFsHostRuntimeV2 h=host(d);
    IfsFsFormatRequestV2 request={.structure_bytes=sizeof request,.variant=1,.inode_count=512,.label="CACHE"};
    assert(options->format_options(&h,&request)==0);
    void *v=mount(&h);unsigned initial_reads=d->reads;
    assert(core->create(v,"/A",1)==0&&core->truncate(v,"/A",1024)==0);
    unsigned mutation_reads=d->reads-initial_reads;
    /* Even a single full inode-table rescan costs 64 reads on this disk.
     * Ordinary mutations must instead apply exact allocation deltas. */
    assert(mutation_reads<64u);
    printf("PASS: create and allocate with 512 inode slots used %u host reads\n",mutation_reads);
    unsigned reads=d->reads;IfsFsAllocationRangeV2 page[3];uint32_t count;
    for(unsigned i=0;i<100;i++)assert(allocation->map(v,0,page,3,&count)==0&&count);
    assert(d->reads==reads);
    uint64_t errors=0;uint32_t old=u32(d->image+B+64+32);
    p32(d->image+B+64+32,99);
    assert(vol->check(v,0,&errors)==0&&errors);
    p32(d->image+B+64+32,old);oracle(d,v);assert(core->unmount(v)==0);
    puts("PASS: 100 allocation queries without media reads; independent integrity scan detects corruption");
}


static void inode_and_append(void)
{
    Disk *d=&disks[0];fresh(d,B,"APPEND");IfsFsHostRuntimeV2 h=host(d);void *v=mount(&h);
    uint64_t total=0,available=0;
    assert(inodes->inode_counts(v,&total,&available)==0&&total==40&&available==39);
    assert(core->create(v,"/A",1)==0);
    assert(inodes->inode_counts(v,&total,&available)==0&&available==38);
    void *a=NULL,*b=NULL;assert(handles->open(v,"/A",IFS_FS_OPEN_WRITE,&a)==0);
    assert(handles->open(v,"/A",IFS_FS_OPEN_WRITE,&b)==0);
    uint64_t off=0;uint32_t n=0;char got[6];
    assert(append_ops->append(v,a,"ONE",3,&off,&n)==0&&off==0&&n==3);
    assert(append_ops->append(v,b,"TWO",3,&off,&n)==0&&off==3&&n==3);
    assert(core->read(v,"/A",0,got,sizeof got)==0&&!memcmp(got,"ONETWO",6));
    assert(core->remove(v,"/A")==0);
    assert(inodes->inode_counts(v,&total,&available)==0&&available==38);
    assert(handles->close(v,a)==0&&handles->close(v,b)==0);
    assert(inodes->inode_counts(v,&total,&available)==0&&available==39);
    oracle(d,v);assert(core->unmount(v)==0);
    puts("PASS: native inode counts, serialized append and deferred-reclamation accounting");
}


/* The simplification must reduce actual resource use, not just the source
 * count. Track only this host's allocations; the original qualification
 * still uses its unmodified independent disk and byte-model oracles. */
static size_t allocation_peak;
static unsigned allocation_calls;
static void *tracked_allocate(void *ctx,size_t n)
{
    (void)ctx;++allocation_calls;
    if(n>allocation_peak)allocation_peak=n;
    return malloc(n);
}
static void simplification_resources(void)
{
    Disk *d=&disks[0];fresh(d,B,"SIMPLE");IfsFsHostRuntimeV2 h=host(d);
    h.allocate=tracked_allocate;
    IfsFsFormatRequestV2 req={.structure_bytes=sizeof req,.variant=1,.inode_count=512,.label="SIMPLE"};
    assert(options->format_options(&h,&req)==0);
    void *v=mount(&h);
    for(unsigned i=0;i<65;i++){
        char path[16];name(path,i);assert(core->create(v,path,1)==0);
    }
    assert(core->remove(v,"/F05")==0&&core->remove(v,"/F33")==0);
    assert(core->truncate(v,"/F06",1024)==0&&core->truncate(v,"/F64",1536)==0);
    unsigned reads=d->reads;uint64_t size=0;
    assert(stat_size(v,"/F64",&size)==0&&size==1536);
    unsigned lookup_reads=d->reads-reads;
    /* 67 visible slots occupy three 512-byte directory blocks, plus the
     * requested inode. Do not regress to one host read per slot. */
    assert(lookup_reads<=4);
    void *dir=NULL;assert(handles->open_dir(v,"/",&dir)==0);
    char indexed[16],streamed[16];
    IfsFsEntryV2 a={.structure_bytes=sizeof a,.name=indexed,.name_capacity=sizeof indexed};
    IfsFsEntryV2 z={.structure_bytes=sizeof z,.name=streamed,.name_capacity=sizeof streamed};
    for(unsigned i=0;i<63;i++){
        assert(core->directory_entry(v,"/",i,&a)==0);
        assert(handles->next_dir(v,dir,&z)==0&&!strcmp(indexed,streamed)&&a.size_bytes==z.size_bytes);
    }
    assert(core->directory_entry(v,"/",63,&a)==IFS_FS_END);
    assert(handles->next_dir(v,dir,&z)==IFS_FS_END&&handles->close_dir(v,dir)==0);
    IfsFsAllocationRangeV2 page[3];uint32_t count=0;
    reads=d->reads;allocation_calls=0;
    for(unsigned i=0;i<100;i++)assert(allocation->map(v,0,page,3,&count)==0&&count);
    assert(d->reads==reads&&!allocation_calls);
    allocation_peak=0;void *plan=NULL;uint64_t moved=0;
    assert(defrag->plan(v,"/",0,&plan)==0);
    size_t peak=allocation_peak;
    /* Old plan allocated 26,692 bytes alone. No allocation in this plan
     * construction should need even 16 KiB after consolidation. */
    assert(peak<16384u);
    assert(defrag->execute(v,plan,&moved)==0&&defrag->verify(v,plan)==0);
    defrag->release_plan(v,plan);oracle(d,v);assert(core->unmount(v)==0);
    /* Nonexclusive readers must still scan media, not borrow another
     * session's bitmap or hold an invalid pointer across an operation. */
    h.capabilities=IFS_FS_HOST_READ_ONLY;h.write_at=NULL;h.flush=NULL;
    v=mount(&h);reads=d->reads;allocation_calls=0;
    assert(allocation->map(v,0,page,3,&count)==0&&count);
    assert(d->reads>reads&&allocation_calls);
    oracle(d,v);assert(core->unmount(v)==0);
    printf("PASS: consolidated directory walk %u host reads, zero-allocation cached queries, largest planning allocation %zu bytes\n",lookup_reads,peak);
}


/* Test real overlapping callers. The provider contract permits BUSY on
 * contention: retry only that status, never a failed write or corruption.
 * Each worker owns its private pathname; all four workers on each volume
 * also append to one common file through independent open handles. */
#define THREADS 8u
#define RECORD_BYTES 16u
#define APPEND_INTERVAL 16u
typedef struct {
    unsigned id,cycles;
    void *volume;
    atomic_uint *ready,*go;
    uint64_t *offsets;
    unsigned busy;
} Worker;
#define RETRY(worker,expression) do { \
    int retry_rc;unsigned tries=0; \
    while((retry_rc=(expression))==IFS_FS_BUSY){ \
        ++(worker)->busy;assert(++tries<1000000u);sched_yield(); \
    } \
    assert(retry_rc==IFS_FS_OK); \
} while(0)
static void record_bytes(unsigned char record[RECORD_BYTES],unsigned worker,unsigned sequence)
{
    p32(record,worker);p32(record+4,sequence);
    p32(record+8,UINT32_C(0xace5b123)^worker);
    p32(record+12,UINT32_C(0x389ae167)^sequence);
}
static void *concurrent_worker(void *opaque)
{
    Worker *w=opaque;char path[16];snprintf(path,sizeof path,"/T%02u",w->id);
    atomic_fetch_add_explicit(w->ready,1u,memory_order_release);
    while(!atomic_load_explicit(w->go,memory_order_acquire))sched_yield();
    RETRY(w,core->create(w->volume,path,IFS_FS_ENTRY_FILE));
    void *shared=NULL;
    RETRY(w,handles->open(w->volume,"/SHARED",IFS_FS_OPEN_WRITE,&shared));
    unsigned char expected[1024]={0},actual[1024],payload[64],record[RECORD_BYTES];
    uint32_t seed=UINT32_C(0x9184aa37)^(w->id+1u),length=0;
    unsigned records=0;
    for(unsigned k=0;k<w->cycles;k++){
        if(k%8u==0){
            uint32_t next=rnd(&seed)%sizeof expected;
            RETRY(w,core->truncate(w->volume,path,next));
            if(next>length)memset(expected+length,0,next-length);
            length=next;
        }else{
            uint32_t off=rnd(&seed)%(sizeof expected-sizeof payload+1u);
            for(unsigned j=0;j<sizeof payload;j++)payload[j]=(unsigned char)rnd(&seed);
            RETRY(w,core->write(w->volume,path,off,payload,sizeof payload));
            if(off>length)memset(expected+length,0,off-length);
            memcpy(expected+off,payload,sizeof payload);
            if(off+sizeof payload>length)length=off+sizeof payload;
        }
        RETRY(w,core->read(w->volume,path,0,actual,length));
        assert(!memcmp(expected,actual,length));
        if(k%APPEND_INTERVAL==0){
            record_bytes(record,w->id,records);
            uint64_t offset=0;uint32_t written=0;
            RETRY(w,append_ops->append(w->volume,shared,record,sizeof record,&offset,&written));
            assert(written==sizeof record&&!(offset%sizeof record));
            w->offsets[records++]=offset;
        }
    }
    RETRY(w,handles->close(w->volume,shared));
    return NULL;
}
static void concurrency(unsigned cycles)
{
    IfsFsHostRuntimeV2 h[2];void *v[2];pthread_t threads[THREADS];Worker workers[THREADS];
    atomic_uint ready=0,go=0;
    unsigned records=(cycles+APPEND_INTERVAL-1u)/APPEND_INTERVAL;
    unsigned per_volume=THREADS/2u*records;
    for(unsigned k=0;k<2;k++){
        fresh(&disks[k],k?4096:B,k?"CONC2":"CONC1");
        h[k]=host(&disks[k]);v[k]=mount(&h[k]);
        assert(core->create(v[k],"/SHARED",IFS_FS_ENTRY_FILE)==0);
    }
    for(unsigned i=0;i<THREADS;i++){
        workers[i]=(Worker){.id=i,.cycles=cycles,.volume=v[i%2u],.ready=&ready,.go=&go,
            .offsets=calloc(records,sizeof(uint64_t))};
        assert(workers[i].offsets);
        assert(!pthread_create(&threads[i],NULL,concurrent_worker,&workers[i]));
    }
    while(atomic_load_explicit(&ready,memory_order_acquire)!=THREADS)sched_yield();
    atomic_store_explicit(&go,1u,memory_order_release);
    uint64_t busy=0;
    for(unsigned i=0;i<THREADS;i++){assert(!pthread_join(threads[i],NULL));busy+=workers[i].busy;}
    for(unsigned k=0;k<2;k++){
        unsigned char *data=malloc((size_t)per_volume*RECORD_BYTES),*seen=calloc(per_volume,1);
        assert(data&&seen);uint64_t length=0;
        assert(stat_size(v[k],"/SHARED",&length)==0&&length==(uint64_t)per_volume*RECORD_BYTES);
        assert(core->read(v[k],"/SHARED",0,data,(uint32_t)length)==0);
        for(unsigned i=k;i<THREADS;i+=2u){
            for(unsigned j=0;j<records;j++){
                uint64_t offset=workers[i].offsets[j],slot=offset/RECORD_BYTES;
                unsigned char expected[RECORD_BYTES];record_bytes(expected,i,j);
                assert(slot<per_volume&&!seen[slot]);seen[slot]=1;
                assert(!memcmp(data+offset,expected,RECORD_BYTES));
            }
            free(workers[i].offsets);
        }
        for(unsigned j=0;j<per_volume;j++)assert(seen[j]);
        free(data);free(seen);oracle(&disks[k],v[k]);
        uint64_t errors=0;assert(vol->check(v[k],0,&errors)==0&&!errors);
        assert(core->unmount(v[k])==0);v[k]=mount(&h[k]);
        oracle(&disks[k],v[k]);assert(core->unmount(v[k])==0);
    }
    printf("PASS: %u threads, %u mutation/read cycles, %u unique serialized append records, %llu BUSY retries, two volumes and independent media validation\n",
        THREADS,THREADS*cycles,THREADS*records,(unsigned long long)busy);
}
#undef RETRY

int main(int argc,char **argv)
{
    setvbuf(stdout,NULL,_IONBF,0);assert(argc==2||(argc>=5&&!strcmp(argv[2],"--image"))||(argc==3&&(!strcmp(argv[2],"--stress")||!strcmp(argv[2],"--concurrent"))));void *lib=dlopen(argv[1],RTLD_NOW|RTLD_LOCAL);
    if(!lib){fprintf(stderr,"%s\n",dlerror());return 1;}
    const IfsFsModuleApiV2 *(*entry)(void)=NULL;void *sym=dlsym(lib,IFS_FS_COMMON_EXPORT_V2);
    assert(sym);memcpy(&entry,&sym,sizeof entry);const IfsFsModuleApiV2 *api=entry();
    assert(api&&api->abi_version==2&&!strcmp(api->format_id,"bfs"));
    core=(const void*)api->query_group(IFS_FS_GROUP_CORE,2,2);
    vol=(const void*)api->query_group(IFS_FS_GROUP_VOLUME,2,2);
    handles=(const void*)api->query_group(IFS_FS_GROUP_HANDLES,2,2);
    meta=(const void*)api->query_group(IFS_FS_GROUP_METADATA,2,2);
    allocation=(const void*)api->query_group(IFS_FS_GROUP_ALLOCATION,2,2);
    defrag=(const void*)api->query_group(IFS_FS_GROUP_DEFRAG,2,2);
    profiles=(const void*)api->query_group(IFS_FS_GROUP_FORMAT_PROFILE,2,2);
    options=ifs_fs_format_options_v2(api);names=ifs_fs_volume_name_v2(api);
    inodes=ifs_fs_volume_inodes_v2(api);append_ops=ifs_fs_handle_append_v2(api);assert(inodes&&append_ops);
    assert(core&&vol&&handles&&meta&&allocation&&defrag&&profiles&&options&&names);
    assert(core->header.capabilities==IFS_FS_CORE_ALL&&handles->header.capabilities==IFS_FS_HANDLE_ALL&&defrag->header.capabilities==IFS_FS_DEFRAG_ALL);
    if(argc==3){
        if(!strcmp(argv[2],"--stress")){
            const uint32_t seeds[]={0x85a31d47u,0x3918f241u,0x71cfbd29u,0xa91c8517u};
            for(unsigned i=0;i<4;i++)sessions_run(50000u,seeds[i]);
            puts("PASS: 200000 deterministic operations across four seeds");
        }else concurrency(2000u);
        assert(dlclose(lib)==0);return 0;
    }
    if(argc!=2){image_exchange(argc,argv);assert(dlclose(lib)==0);return 0;}
    puts("PASS: canonical V2 ABI discovery");
    sessions_run(2000u,0x85a31d47u);handles_and_metadata();crashes();corruption_and_access();native_compaction();foreign_padding();automatic_compaction();timestamps_and_orphans();format_options_and_limits();native_names_and_replace();growth_intelligence();cached_accounting();inode_and_append();simplification_resources();
    assert(dlclose(lib)==0);puts("PASS: independent BFS qualification");return 0;
}
