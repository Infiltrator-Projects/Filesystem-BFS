/* SPDX-License-Identifier: GPL-3.0-or-later
 * SCO/UnixWare Boot File System (BFS), NOT BeFS.
 * Native Common V2 implementation of the fixed little-endian disk
 * structures. BFS has contiguous file allocations by design: ordinary
 * defrag compacts inter-file holes; growth reserves adjacent free blocks.
 * Newly formatted media have native clean superblocks, without a private
 * persistent signature. Native downward compaction uses standard sanity
 * words. Ordinary metadata is synchronously published in native records.
 */
#include <infiltratr/filesystem_module_v2.h>
#include "filesystem_partition_provider_v2.h"
#include <infiltratr/filesystem_format_choices_v2.h>
#include <infiltratr/filesystem_media_v2.h>
#include <stdint.h>
#include <stddef.h>
#include <stdatomic.h>

/* GCC may lower aggregate initialization to these routines even in
 * a freestanding LTO build. Keep the implementations private and
 * independent of libc, including when native optimizations are enabled. */
__attribute__((visibility("hidden"),used,externally_visible))
void *memset(void *dst,int value,size_t n)
{ volatile unsigned char *p=dst;while(n--)*p++=(unsigned char)value;return dst; }
__attribute__((visibility("hidden"),used,externally_visible))
void *memcpy(void *dst,const void *src,size_t n)
{ volatile unsigned char *p=dst;const volatile unsigned char *q=src;while(n--)*p++=*q++;return dst; }

enum { B=512, I=64, D=16, ROOT=2, MAXINO=513, MAXNAME=14,
       NATIVE_INODES=512, ROOT_BLOCKS=16, DIR_LIMIT=512 };
#define MAGIC UINT32_C(0x1badface)
#define NONE UINT32_MAX
/* UnixWare documents 128 MiB as the supported boot filesystem limit. */
#define NATIVE_MAX_BYTES (UINT64_C(128)*1024u*1024u)
enum { STATE_CLEAN, STATE_RECOVERY_REQUIRED };
static int pending(unsigned state){return state!=STATE_CLEAN;}

#define copy(d,s,n) ((void)memcpy((d),(s),(n)))
#define zero(d,n) ((void)memset((d),0,(n)))
static int eq(const void *a,const void *b,size_t n)
{ const uint8_t *x=a,*y=b;while(n--)if(*x++!=*y++)return 0;return 1; }
static uint16_t get16(const uint8_t *p)
{ return (uint16_t)(p[0]|((uint16_t)p[1]<<8)); }
static uint32_t get32(const uint8_t *p)
{ return (uint32_t)get16(p)|((uint32_t)get16(p+2)<<16); }
static void put16(uint8_t *p,uint32_t v)
{ p[0]=(uint8_t)v;p[1]=(uint8_t)(v>>8); }
static void put32(uint8_t *p,uint32_t v)
{ put16(p,v);put16(p+2,v>>16); }
static uint32_t namelen(const uint8_t *p,uint32_t max)
{ uint32_t n=0;while(n<max && p[n])++n;return n; }

typedef struct { uint32_t data,total,maxino; uint64_t bytes; } Geometry;
typedef struct { uint32_t ino,type,first,last,size,links; } Node;
typedef struct {
    uint32_t inode,slot,kind;
    uint8_t old_inode[I],new_inode[I],old_dir[D],new_dir[D];
    uint8_t old_super[8],new_super[8];
} Intent;
/* One record is both a relocation instruction and its verification
 * target. A file already in the required position has from == target. */
typedef struct { uint32_t ino,from,target,count,size,reserve; } Relocation;
typedef struct {
    uint32_t files,executed,placements;
    Relocation move[];
} Plan;
typedef struct OpenState {
    uintptr_t token;
    uint32_t inode,flags,next_entry,directory;
    struct OpenState *next;
} OpenState;
typedef struct {
    IfsFsHostRuntimeV2 h;Geometry g;Node root;
    uintptr_t token,plan_token,plan_generation;
    unsigned journal;uint64_t recovered,free_blocks,free_inodes;
    uint8_t *allocation_cache;
    Plan *plan;OpenState *open;
} Session;
typedef struct SessionRecord {
    Session value;
    struct SessionRecord *next;
} SessionRecord;
static Session *current;
static SessionRecord *sessions;
static uintptr_t mount_generation;
static uintptr_t handle_generation;
#define s (*current)
static atomic_flag gate=ATOMIC_FLAG_INIT;
static int enter(void)
{ return !atomic_flag_test_and_set_explicit(&gate,memory_order_acquire); }
static int leave(int rc)
{ atomic_flag_clear_explicit(&gate,memory_order_release);return rc; }
static int live(void *v)
{ return current && s.token && (uintptr_t)v==s.token; }
static SessionRecord *find_session(void *v)
{
    for(SessionRecord *record=sessions;record;record=record->next)
        if(record->value.token==(uintptr_t)v)return record;
    return NULL;
}
static OpenState *find_open(void *token,uint32_t directory)
{
    for(OpenState *state=s.open;state;state=state->next)
        if(state->token==(uintptr_t)token && state->directory==directory)return state;
    return NULL;
}
/* Native timestamps use unsigned 32-bit seconds. */
static uint32_t timestamp(const IfsFsHostRuntimeV2 *h)
{
    uint64_t t=h->realtime_ns?h->realtime_ns(h->context)/UINT64_C(1000000000):0u;
    return t>UINT32_MAX?UINT32_MAX:(uint32_t)t;
}
static int cancelled(const IfsFsHostRuntimeV2 *h)
{ return h->cancelled && h->cancelled(h->context); }
static int writable(const IfsFsHostRuntimeV2 *h)
{
    return !(h->capabilities&IFS_FS_HOST_READ_ONLY) &&
        (h->capabilities&IFS_FS_HOST_EXCLUSIVE) &&
        (h->capabilities&IFS_FS_HOST_DURABLE) && h->write_at && h->flush;
}
static int rd(const IfsFsHostRuntimeV2 *h,uint64_t at,void *p,uint32_t n)
{ return ifs_fs_host_read_bytes_v2(h,at,p,n); }
static int wr(const IfsFsHostRuntimeV2 *h,uint64_t at,const void *p,uint32_t n)
{ return ifs_fs_host_write_bytes_v2(h,at,p,n); }
static int barrier(const IfsFsHostRuntimeV2 *h)
{ return h->flush(h->context)==0?IFS_FS_OK:IFS_FS_IO_ERROR; }
static int durable(const IfsFsHostRuntimeV2 *h,uint64_t at,const void *p,uint32_t n)
{ int rc=wr(h,at,p,n);return rc==IFS_FS_OK?barrier(h):rc; }

static int geometry(const IfsFsHostRuntimeV2 *h,uint8_t raw[B],Geometry *g)
{
    if(!ifs_fs_host_v2_valid(h))return IFS_FS_INVALID;
    if(h->volume_bytes<3u*B)return IFS_FS_NOT_FOUND;
    int rc=rd(h,0,raw,B);if(rc!=IFS_FS_OK)return rc;
    if(get32(raw)!=MAGIC)return IFS_FS_NOT_FOUND;
    const uint32_t start=get32(raw+4),end=get32(raw+8);
    const uint64_t bytes=(uint64_t)end+1u;
    if(start<B+I || (start-B)%I || bytes% B || bytes>h->volume_bytes ||
       bytes<=start)return IFS_FS_CORRUPT;
    uint32_t data=(uint32_t)(((uint64_t)start+B-1u)/B);
    uint32_t total=(uint32_t)(bytes/B),maxino=(start-B)/I+ROOT-1u;
    if(data>=total || maxino<ROOT || maxino>MAXINO)return IFS_FS_CORRUPT;
    *g=(Geometry){data,total,maxino,bytes};return IFS_FS_OK;
}
static uint64_t inode_at(uint32_t ino)
{ return B+(uint64_t)(ino-ROOT)*I; }
/* Address publication alone must never change native file timestamps. */
static void extent_address(uint8_t raw[I],uint32_t start,uint32_t size,uint32_t count)
{
    put32(raw+4,start);put32(raw+8,size?start+count-1u:0u);
    put32(raw+12,size?(uint32_t)((uint64_t)start*B+size-1u):NONE);
}
static int decode(const Geometry *g,uint32_t ino,const uint8_t raw[I],Node *n)
{
    zero(n,sizeof *n);
    if(!get16(raw))return IFS_FS_NOT_FOUND;
    if(get16(raw)!=ino || ino<ROOT || ino>g->maxino)return IFS_FS_CORRUPT;
    n->ino=ino;n->first=get32(raw+4);n->last=get32(raw+8);
    n->type=get32(raw+16);n->links=get32(raw+32);
    const uint32_t end=get32(raw+12);
    /* A regular zero-link inode remains allocated while its last open
     * handle exists. It is never reachable through a directory entry. */
    if(n->type!=(ino==ROOT?2u:1u) || (ino==ROOT&&!n->links))return IFS_FS_CORRUPT;
    if(!n->first) {
        if(n->last || ino==ROOT)return IFS_FS_CORRUPT;
        return IFS_FS_OK;
    }
    if(n->first<g->data || n->last<n->first || n->last>=g->total ||
       (uint64_t)end<(uint64_t)n->first*B ||
       (uint64_t)end>=((uint64_t)n->last+1u)*B)return IFS_FS_CORRUPT;
    uint64_t size=(uint64_t)end+1u-(uint64_t)n->first*B;
    if(size>UINT32_MAX)return IFS_FS_CORRUPT;
    n->size=(uint32_t)size;
    if(ino==ROOT && (n->size%D || n->size/D>DIR_LIMIT))
        return IFS_FS_CORRUPT;
    return IFS_FS_OK;
}
static int node_read(const IfsFsHostRuntimeV2 *h,const Geometry *g,
                     uint32_t ino,Node *n,uint8_t raw[I])
{
    if(ino<ROOT || ino>g->maxino)return IFS_FS_INVALID;
    int rc=rd(h,inode_at(ino),raw,I);
    return rc==IFS_FS_OK?decode(g,ino,raw,n):rc;
}
static uint32_t blocks(const Node *n)
{ return n->first?n->last-n->first+1u:0u; }
static uint64_t dir_at(const Node *root,uint32_t index)
{ return (uint64_t)root->first*B+(uint64_t)index*D; }
static int valid_name(const uint8_t *p,uint32_t n)
{
    if(!n || n>MAXNAME || (n==1u && p[0]=='.') ||
       (n==2u && p[0]=='.' && p[1]=='.'))return 0;
    for(uint32_t i=0;i<n;++i)
        if(!p[i] || p[i]=='/')return 0;
    return 1;
}
static int path_name(const char *path,const uint8_t **p,uint32_t *n)
{
    if(!path || path[0]!='/')return IFS_FS_INVALID;
    *p=(const uint8_t *)path+1;*n=0;
    while(*n<=MAXNAME && (*p)[*n])++*n;
    return valid_name(*p,*n)?IFS_FS_OK:IFS_FS_INVALID;
}
static int root_path(const char *p)
{ return p && p[0]=='/' && !p[1]; }
static int bit(const uint8_t *map,uint32_t b)
{ return (map[b/8u]&(uint8_t)(1u<<(b%8u)))!=0; }
static void setbit(uint8_t *map,uint32_t b,int used)
{
    uint8_t mask=(uint8_t)(1u<<(b%8u));
    if(used)map[b/8u]|=mask;else map[b/8u]&=(uint8_t)~mask;
}
static void range_set(uint8_t *map,uint32_t start,uint32_t n,int used)
{ for(uint32_t i=0;i<n;++i)setbit(map,start+i,used); }
static int range_free(const Geometry *g,const uint8_t *map,uint32_t start,uint32_t n)
{
    if(start<g->data || start>=g->total || n>g->total-start)return 0;
    for(uint32_t i=0;i<n;++i)if(bit(map,start+i))return 0;
    return 1;
}
static uint32_t find_run(const Geometry *g,const uint8_t *map,uint32_t first,uint32_t n)
{
    uint32_t run=0;
    if(first<g->data)first=g->data;
    for(uint32_t i=first;i<g->total;++i) {
        if(bit(map,i))run=0;
        else if(++run==n)return i-run+1u;
    }
    return 0;
}
/* Full inode ownership and root namespace validation. Hard links are
 * counted, not treated as duplicated physical allocations. Reject
 * overlapping file extents, unreferenced inodes, duplicate names and
 * out-of-range directory entries before exposing a writable session. */
static int inode_open(uint32_t ino)
{
    for(OpenState *o=s.open;o;o=o->next)if(!o->directory&&o->inode==ino)return 1;
    return 0;
}
static int scan_media(const IfsFsHostRuntimeV2 *h,const Geometry *g,Node *nodes,
                      uint8_t **map_out,uint64_t *free_out,uint64_t *repaired)
{
    uint32_t refs[MAXINO+1u]={0};
    const uint32_t mb=g->total/8u+1u;
    uint8_t *map=h->allocate(h->context,mb),*entries=NULL;
    if(!map)return IFS_FS_NO_MEMORY;
    zero(map,mb);zero(nodes,(g->maxino+1u)*sizeof *nodes);
    range_set(map,0,g->data,1);
    uint64_t used=0u;int rc=IFS_FS_OK;
    /* Read one native table block for eight inode records, rather than
     * repeating the same physical read for each record. */
    uint8_t inode_block[B];
    for(uint32_t ino=ROOT;ino<=g->maxino;++ino) {
        if(cancelled(h)){rc=IFS_FS_BUSY;goto done;}
        uint32_t index=ino-ROOT;
        if(!(index%(B/I))){
            uint32_t remaining=(g->maxino-ino+1u)*I;
            rc=rd(h,inode_at(ino),inode_block,remaining<B?remaining:B);
            if(rc!=IFS_FS_OK)goto done;
        }
        Node n;rc=decode(g,ino,inode_block+(index%(B/I))*I,&n);
        if(rc==IFS_FS_NOT_FOUND){if(ino==ROOT){rc=IFS_FS_CORRUPT;goto done;}continue;}
        if(rc!=IFS_FS_OK)goto done;
        nodes[ino]=n;
        uint32_t count=blocks(&n);
        if(count && !range_free(g,map,n.first,count)){rc=IFS_FS_CORRUPT;goto done;}
        if(count)range_set(map,n.first,count,1);
        used+=count;
    }
    const Node *root=&nodes[ROOT];
    entries=h->allocate(h->context,root->size);
    if(!entries){rc=IFS_FS_NO_MEMORY;goto done;}
    rc=rd(h,(uint64_t)root->first*B,entries,root->size);
    if(rc!=IFS_FS_OK)goto done;
    unsigned dot=0u,dotdot=0u;
    uint16_t name_index[2u*DIR_LIMIT]={0};
    for(uint32_t i=0;i<root->size/D;++i) {
        const uint8_t *e=entries+(uint64_t)i*D;const uint32_t ino=get16(e);
        if(!ino)continue;
        const uint32_t n=namelen(e+2,MAXNAME);
        if(ino<ROOT || ino>g->maxino || !nodes[ino].ino){rc=IFS_FS_CORRUPT;goto done;}
        if(ino==ROOT) {
            if(n==1u && e[2]=='.')++dot;
            else if(n==2u && e[2]=='.' && e[3]=='.')++dotdot;
            else {rc=IFS_FS_CORRUPT;goto done;}
        } else if(!valid_name(e+2,n)){rc=IFS_FS_CORRUPT;goto done;}
        /* A half-full hash table avoids quadratic duplicate-name scans.
         * Resolve every collision by comparing the actual native name. */
        uint32_t hash=UINT32_C(2166136261);
        for(uint32_t k=0;k<n;k++)hash=(hash^e[2+k])*UINT32_C(16777619);
        uint32_t bucket=hash%(2u*DIR_LIMIT);
        while(name_index[bucket]){
            const uint8_t *prev=entries+(uint32_t)(name_index[bucket]-1u)*D;
            if(namelen(prev+2,MAXNAME)==n&&eq(prev+2,e+2,n)){rc=IFS_FS_CORRUPT;goto done;}
            bucket=(bucket+1u)%(2u*DIR_LIMIT);
        }
        name_index[bucket]=(uint16_t)(i+1u);
        ++refs[ino];
    }
    if(dot!=1u || dotdot!=1u){rc=IFS_FS_CORRUPT;goto done;}
    uint32_t incomplete=0u;
    uint8_t reclaim[MAXINO+1u]={0};
    for(uint32_t ino=ROOT;ino<=g->maxino;++ino) {
        if(!nodes[ino].ino)continue;
        uint32_t links=nodes[ino].links;
        if(!links){
            if(refs[ino]){rc=IFS_FS_CORRUPT;goto done;}
            /* The mounted session owns live unlinked handles. A reboot
             * destroys those handles, so zero-link inodes become reclaimable. */
            if(current && h==&s.h && inode_open(ino))continue;
            if(!repaired||!writable(h)){rc=IFS_FS_CORRUPT;goto done;}
            reclaim[ino]=1;continue;
        }
        if(refs[ino]==links)continue;
        if(!repaired||!writable(h)||ino==ROOT||incomplete||
           refs[ino]>=links||links-refs[ino]!=1u){rc=IFS_FS_CORRUPT;goto done;}
        incomplete=ino;reclaim[ino]=1;
    }
    if(used>g->total-g->data){rc=IFS_FS_CORRUPT;goto done;}
    /* Validate every extent and namespace reference before repairing any
     * record. A live zero-link inode retains its allocation until close. */
    for(uint32_t ino=ROOT+1u;ino<=g->maxino;++ino)if(reclaim[ino]){
        uint8_t raw[I];Node n=nodes[ino];
        rc=rd(h,inode_at(ino),raw,I);if(rc!=IFS_FS_OK)goto done;
        if(refs[ino])put32(raw+32,refs[ino]);else zero(raw,I);
        rc=durable(h,inode_at(ino),raw,I);if(rc!=IFS_FS_OK)goto done;
        if(refs[ino])nodes[ino].links=refs[ino];
        else {uint32_t count=blocks(&n);if(count)range_set(map,n.first,count,0);
            used-=count;zero(&nodes[ino],sizeof nodes[ino]);}
        ++*repaired;
    }
    *free_out=g->total-g->data-used;
    *map_out=map;map=NULL;rc=IFS_FS_OK;
done:
    if(entries)h->release(h->context,entries);
    if(map)h->release(h->context,map);
    return rc;
}
static int scan(const IfsFsHostRuntimeV2 *h,const Geometry *g,Node *nodes,
                uint8_t **map_out,uint64_t *free_out)
{ return scan_media(h,g,nodes,map_out,free_out,NULL); }
/* Stack-local directory cursor. A traversal reads each block at most once;
 * nothing remains cached across namespace changes. */
typedef struct { uint32_t block;uint8_t bytes[B]; } DirCursor;
static int dir_read(const IfsFsHostRuntimeV2 *h,const Node *root,DirCursor *cursor,uint32_t index,uint8_t out[D])
{
    uint32_t byte=index*D,block=byte/B;
    if(byte>=root->size)return IFS_FS_END;
    if(cursor->block!=block){
        uint32_t length=root->size-block*B;
        if(length>B)length=B;
        int rc=rd(h,dir_at(root,block*(B/D)),cursor->bytes,length);
        if(rc!=IFS_FS_OK)return rc;
        cursor->block=block;
    }
    copy(out,cursor->bytes+byte%B,D);return IFS_FS_OK;
}
static int lookup(const IfsFsHostRuntimeV2 *h,const Geometry *g,const Node *root,
                  const char *path,Node *node,uint32_t *slot,uint8_t raw[I])
{
    if(root_path(path)){if(slot)*slot=NONE;return node_read(h,g,ROOT,node,raw);}
    const uint8_t *name;uint32_t n;
    int rc=path_name(path,&name,&n);if(rc!=IFS_FS_OK)return rc;
    DirCursor cursor={.block=NONE};
    for(uint32_t j=0;j<root->size/D;++j) {
        uint8_t e[D];rc=dir_read(h,root,&cursor,j,e);if(rc!=IFS_FS_OK)return rc;
        if(get16(e) && namelen(e+2,MAXNAME)==n && eq(e+2,name,n)) {
            if(slot)*slot=j;
            return node_read(h,g,get16(e),node,raw);
        }
    }
    return IFS_FS_NOT_FOUND;
}
/* The four original words are the only on-media recovery state.
 * Other superblock bytes are opaque and are never used for redo. */
static int decode_state(const uint8_t raw[B],const Geometry *g,unsigned *state)
{
    uint32_t from=get32(raw+12),to=get32(raw+16),bf=get32(raw+20),bt=get32(raw+24);
    if(from==NONE&&to==NONE&&bf==NONE&&bt==NONE){*state=STATE_CLEAN;return IFS_FS_OK;}
    if(bf>=g->total||bt<g->data||bt>=bf||
       (from!=NONE&&from!=bf)||(to!=NONE&&to!=bt))return IFS_FS_CORRUPT;
    *state=STATE_RECOVERY_REQUIRED;return IFS_FS_OK;
}

/* Native sanity words describe a downward move. Each transfer is no larger
 * than the gap, so the source of the last recorded chunk survives even if
 * power is lost during the copy. The inode is published only at completion.
 * Reserved superblock bytes and inode timestamps are never used as scratch. */
static int native_cursor(const IfsFsHostRuntimeV2 *h,uint32_t from,uint32_t to)
{
    uint8_t words[16];put32(words,from);put32(words+4,to);
    put32(words+8,from);put32(words+12,to);
    return durable(h,12,words,sizeof words);
}
static int native_shift(const IfsFsHostRuntimeV2 *h,const Geometry *g,
                        const Node *n,uint8_t inode[I],uint32_t from,uint32_t to)
{
    if(!n->first || from<n->first || from>n->last || to<g->data || to>=from)
        return IFS_FS_CORRUPT;
    uint32_t gap=from-to;
    if(gap>n->first-g->data)return IFS_FS_CORRUPT;
    uint32_t dest=n->first-gap,last=n->last-gap;
    /* Validate all inode extents before touching the destination. Namespace
     * validation is deferred until the move is complete because a partly
     * shifted root directory may no longer be readable at its old address. */
    for(uint32_t ino=ROOT;ino<=g->maxino;ino++){
        if(ino==n->ino)continue;
        Node peer;uint8_t raw[I];int rc=node_read(h,g,ino,&peer,raw);
        if(rc==IFS_FS_NOT_FOUND)continue;
        if(rc!=IFS_FS_OK)return rc;
        if(peer.first && ((peer.first<=n->last&&peer.last>=n->first) ||
           (peer.first<=last&&peer.last>=dest)))return IFS_FS_CORRUPT;
    }
    uint8_t buf[4096],verify[4096];
    while(from<=n->last){
        if(cancelled(h))return IFS_FS_BUSY;
        uint32_t count=n->last-from+1u;
        if(count>gap)count=gap;
        if(count>sizeof buf/B)count=sizeof buf/B;
        uint32_t bytes=count*B;
        int rc=native_cursor(h,from,to);
        if(rc==IFS_FS_OK)rc=rd(h,(uint64_t)from*B,buf,bytes);
        if(rc==IFS_FS_OK)rc=durable(h,(uint64_t)to*B,buf,bytes);
        if(rc==IFS_FS_OK)rc=rd(h,(uint64_t)to*B,verify,bytes);
        if(rc!=IFS_FS_OK)return rc;
        if(!eq(buf,verify,bytes))return IFS_FS_CORRUPT;
        from+=count;to+=count;
    }
    extent_address(inode,dest,n->size,blocks(n));
    int rc=durable(h,inode_at(n->ino),inode,I);
    return rc==IFS_FS_OK?native_cursor(h,NONE,NONE):rc;
}
static int native_recover(const IfsFsHostRuntimeV2 *h,const Geometry *g,const uint8_t raw[B])
{
    uint32_t from=get32(raw+20),to=get32(raw+24);
    Node source={0},destination={0};uint8_t inode[I]={0};
    if(from>=g->total || to<g->data || to>=from)return IFS_FS_CORRUPT;
    for(uint32_t ino=ROOT;ino<=g->maxino;ino++){
        Node n;uint8_t tmp[I];int rc=node_read(h,g,ino,&n,tmp);
        if(rc==IFS_FS_NOT_FOUND)continue;
        if(rc!=IFS_FS_OK)return rc;
        if(!n.first)continue;
        if(n.first<=from && from<=n.last){
            if(source.ino)return IFS_FS_CORRUPT;
            source=n;copy(inode,tmp,I);
        }
        if(n.first<=to && to<=n.last){
            if(destination.ino)return IFS_FS_CORRUPT;
            destination=n;
        }
    }
    if(source.ino){
        if(destination.ino && destination.ino!=source.ino)return IFS_FS_CORRUPT;
        return native_shift(h,g,&source,inode,from,to);
    }
    /* Inode already published: last recorded transfer lies in its new
     * extent and the corresponding source cursor lies beyond that extent.
     * Verify the full namespace/ownership map before clearing the marker. */
    if(!destination.ino || from<=destination.last || destination.last-to>=from-to)
        return IFS_FS_CORRUPT;
    Node *nodes=h->allocate(h->context,(g->maxino+1u)*sizeof *nodes);
    if(!nodes)return IFS_FS_NO_MEMORY;
    uint8_t *map=NULL;uint64_t free_count;
    int rc=scan(h,g,nodes,&map,&free_count);
    if(map)h->release(h->context,map);
    h->release(h->context,nodes);
    return rc==IFS_FS_OK?native_cursor(h,NONE,NONE):rc;
}

/* Only publish standard BFS inode and directory records. Data has already
 * been copied and flushed. Ordered namespace writes avoid dangling names.
 * Single-record changes require no extra on-disk transaction state. */
static int publish_intent(const IfsFsHostRuntimeV2 *h,const Geometry *g,const Intent *j)
{
    if(j->kind){
        uint32_t offset=j->kind==1u?34u:j->kind==2u?8u:28u,bytes=j->kind==2u?4u:6u;
        if(j->kind>3u)return IFS_FS_INVALID;
        uint8_t current[8];int rc=rd(h,offset,current,bytes);
        if(rc!=IFS_FS_OK)return rc;
        if(!eq(current,j->old_super,bytes))return IFS_FS_CORRUPT;
        return durable(h,offset,j->new_super,bytes);
    }
    uint8_t raw[I],dir[D];Node old,n,root;
    int rc=rd(h,inode_at(j->inode),raw,I);if(rc!=IFS_FS_OK)return rc;
    if(!eq(raw,j->old_inode,I))return IFS_FS_CORRUPT;
    rc=decode(g,j->inode,j->old_inode,&old);
    if(rc!=IFS_FS_OK&&rc!=IFS_FS_NOT_FOUND)return rc;
    rc=decode(g,j->inode,j->new_inode,&n);
    if(rc!=IFS_FS_OK&&rc!=IFS_FS_NOT_FOUND)return rc;
    if(!old.ino&&!n.ino)return IFS_FS_CORRUPT;
    if(j->inode==ROOT&&(old.ino!=ROOT||n.ino!=ROOT||j->slot!=NONE))return IFS_FS_CORRUPT;
    if(n.ino&&n.first){
        if(!current||h!=&s.h||!s.allocation_cache)return IFS_FS_CORRUPT;
        for(uint32_t block=n.first;block<=n.last;++block)
            if(bit(s.allocation_cache,block)&&(!old.first||block<old.first||block>old.last))return IFS_FS_CORRUPT;
    }
    uint32_t a=0,b=0;
    if(j->slot!=NONE){
        rc=node_read(h,g,ROOT,&root,raw);if(rc!=IFS_FS_OK)return rc;
        if(j->slot>=root.size/D)return IFS_FS_CORRUPT;
        rc=rd(h,dir_at(&root,j->slot),dir,D);if(rc!=IFS_FS_OK)return rc;
        if(!eq(dir,j->old_dir,D))return IFS_FS_CORRUPT;
        a=get16(j->old_dir);b=get16(j->new_dir);
        if((a&&a!=j->inode)||(b&&b!=j->inode)||(!a&&!b)||
           (b&&!valid_name(j->new_dir+2,namelen(j->new_dir+2,MAXNAME))))return IFS_FS_CORRUPT;
        if(a&&!b){
            if(!old.ino||old.links!=(n.ino?n.links:0u)+1u)return IFS_FS_CORRUPT;
            rc=durable(h,dir_at(&root,j->slot),j->new_dir,D);
            if(rc!=IFS_FS_OK)return rc;
        }else if(!a&&b){
            if(!n.ino||n.links!=(old.ino?old.links:0u)+1u)return IFS_FS_CORRUPT;
        }else if(!old.ino||!n.ino||old.links!=n.links)return IFS_FS_CORRUPT;
    }else if(!old.ino||(!n.ino?old.links!=0u:old.links!=n.links))return IFS_FS_CORRUPT;
    if(!eq(j->old_inode,j->new_inode,I)){
        rc=durable(h,inode_at(j->inode),j->new_inode,I);
        if(rc!=IFS_FS_OK)return rc;
    }
    if(b&&!eq(j->old_dir,j->new_dir,D)){
        rc=durable(h,dir_at(&root,j->slot),j->new_dir,D);if(rc!=IFS_FS_OK)return rc;
    }
    if(j->slot!=NONE&&h->realtime_ns){
        rc=rd(h,inode_at(ROOT),raw,I);if(rc!=IFS_FS_OK)return rc;
        uint32_t now=timestamp(h);
        if(get32(raw+36)!=now||get32(raw+40)!=now||get32(raw+44)!=now){
            put32(raw+36,now);put32(raw+40,now);put32(raw+44,now);
            return durable(h,inode_at(ROOT),raw,I);
        }
    }
    return IFS_FS_OK;
}
static void info(IfsFsVolumeInfoV2 *o)
{
    o->variant=1u;o->max_name_bytes=MAXNAME;o->block_bytes=B;
    o->total_bytes=(uint64_t)(s.g.total-s.g.data)*B;
    o->free_bytes=s.free_blocks*B;
}
static void drop_plan(void)
{
    if(s.plan)s.h.release(s.h.context,s.plan);
    s.plan=NULL;s.plan_token=0;
}
static int refresh_media(uint64_t *repaired)
{
    Node *nodes=s.h.allocate(s.h.context,(MAXINO+1u)*sizeof *nodes);
    if(!nodes)return IFS_FS_NO_MEMORY;
    uint8_t *map=NULL;int rc=scan_media(&s.h,&s.g,nodes,&map,&s.free_blocks,repaired);
    if(rc==IFS_FS_OK){
        s.root=nodes[ROOT];s.free_inodes=0;
        for(uint32_t ino=ROOT;ino<=s.g.maxino;ino++)if(!nodes[ino].ino)++s.free_inodes;
        /* Only the sole exclusive writer may reuse its validated bitmap.
         * Rebuild after each published mutation, recovery and resize. */
        if(s.allocation_cache)s.h.release(s.h.context,s.allocation_cache);
        s.allocation_cache=NULL;
        if(writable(&s.h)){s.allocation_cache=map;map=NULL;}
    }
    if(map)s.h.release(s.h.context,map);
    s.h.release(s.h.context,nodes);return rc;
}
static int refresh(void){return refresh_media(NULL);}
/* The exclusive mount owns the validated bitmap. Publish the disk first;
 * only then apply the exact inode delta to the in-memory accounting. A
 * failed write or inconsistent delta leaves the session recovery-required.
 * Resizing and native overlapping compaction still rebuild from media.
 * The independently invoked CHECK operation always scans real media. */
static int account_intent(const Intent *j)
{
    if(j->kind)return IFS_FS_OK;
    if(!s.allocation_cache)return IFS_FS_CORRUPT;
    Node old,n;
    int rc=decode(&s.g,j->inode,j->old_inode,&old);
    if(rc!=IFS_FS_OK&&rc!=IFS_FS_NOT_FOUND)return rc;
    rc=decode(&s.g,j->inode,j->new_inode,&n);
    if(rc!=IFS_FS_OK&&rc!=IFS_FS_NOT_FOUND)return rc;
    uint32_t before=blocks(&old),after=blocks(&n);
    if(s.free_blocks+before<after)return IFS_FS_CORRUPT;
    if(!old.ino&&n.ino&&!s.free_inodes)return IFS_FS_CORRUPT;
    if(old.ino&&!n.ino&&s.free_inodes>=s.g.maxino-ROOT+1u)return IFS_FS_CORRUPT;
    for(uint32_t k=0;k<before;k++)if(!bit(s.allocation_cache,old.first+k))return IFS_FS_CORRUPT;
    for(uint32_t k=0;k<after;k++){
        uint32_t b=n.first+k;
        if(bit(s.allocation_cache,b)&&(!before||b<old.first||b>old.last))return IFS_FS_CORRUPT;
    }
    if(before)range_set(s.allocation_cache,old.first,before,0);
    if(after)range_set(s.allocation_cache,n.first,after,1);
    s.free_blocks=s.free_blocks+before-after;
    if(!old.ino&&n.ino)--s.free_inodes;
    else if(old.ino&&!n.ino)++s.free_inodes;
    if(j->inode==ROOT)s.root=n;
    return IFS_FS_OK;
}
static int commit(Intent *j)
{
    s.journal=STATE_RECOVERY_REQUIRED;
    int rc=publish_intent(&s.h,&s.g,j);
    if(rc==IFS_FS_OK&&j->kind==2u){
        uint8_t raw[B];Geometry actual;
        rc=geometry(&s.h,raw,&actual);if(rc==IFS_FS_OK){s.g=actual;rc=refresh();}
    }else if(rc==IFS_FS_OK)rc=account_intent(j);
    if(rc==IFS_FS_OK)s.journal=STATE_CLEAN;
    return rc;
}
static int probe_impl(const IfsFsHostRuntimeV2 *h,uint32_t *variant)
{
    if(!variant)return IFS_FS_INVALID;
    *variant=0;
    uint8_t raw[B];Geometry g;unsigned state;
    int rc=geometry(h,raw,&g);
    if(rc==IFS_FS_OK)rc=decode_state(raw,&g,&state);
    if(rc==IFS_FS_OK)*variant=1u;
    return rc;
}
/* Both mount and explicit repair read, recover, then revalidate the same
 * native geometry. Read-only mounts never attempt recovery writes. */
static int clean_geometry(const IfsFsHostRuntimeV2 *h,Geometry *g,uint64_t *recovered)
{
    uint8_t raw[B];unsigned state;
    int rc=geometry(h,raw,g);if(rc!=IFS_FS_OK)return rc;
    rc=decode_state(raw,g,&state);if(rc!=IFS_FS_OK||!pending(state))return rc;
    if(!writable(h))return IFS_FS_ACCESS;
    rc=native_recover(h,g,raw);if(rc!=IFS_FS_OK)return rc;
    ++*recovered;
    rc=geometry(h,raw,g);if(rc!=IFS_FS_OK)return rc;
    rc=decode_state(raw,g,&state);
    return rc!=IFS_FS_OK?rc:pending(state)?IFS_FS_CORRUPT:IFS_FS_OK;
}
static int mount_impl(const IfsFsHostRuntimeV2 *h,void **v,IfsFsVolumeInfoV2 *o)
{
    if(!v || !o || o->structure_bytes<sizeof *o)return IFS_FS_INVALID;
    *v=NULL;
    if(mount_generation==UINTPTR_MAX)return IFS_FS_NO_SPACE;
    Geometry g;s.recovered=0u;
    int rc=clean_geometry(h,&g,&s.recovered);if(rc!=IFS_FS_OK)return rc;
    zero(&s.h,sizeof s.h);
    size_t bytes=h->structure_bytes<sizeof s.h?h->structure_bytes:sizeof s.h;
    copy(&s.h,h,bytes);s.h.structure_bytes=(uint32_t)bytes;
    s.g=g;s.journal=STATE_CLEAN;
    rc=refresh_media(writable(h)?&s.recovered:NULL);
    if(rc!=IFS_FS_OK){zero(&s.h,sizeof s.h);return rc;}
    s.token=++mount_generation;info(o);*v=(void *)s.token;return IFS_FS_OK;
}
static int unmount_impl(void *v)
{
    if(!live(v))return IFS_FS_INVALID;
    if(s.open)return IFS_FS_BUSY;
    drop_plan();if(s.allocation_cache)s.h.release(s.h.context,s.allocation_cache);
    s.allocation_cache=NULL;s.token=0;zero(&s.h,sizeof s.h);return IFS_FS_OK;
}
static int usable(void *v)
{
    if(!live(v))return IFS_FS_INVALID;
    return pending(s.journal)?IFS_FS_IO_ERROR:IFS_FS_OK;
}
static int mutate(void *v,int plan)
{
    int rc=usable(v);if(rc!=IFS_FS_OK)return rc;
    if(!writable(&s.h))return IFS_FS_ACCESS;
    if(s.plan && !plan)return IFS_FS_BUSY;
    return IFS_FS_OK;
}
static int entry(const Node *n,const uint8_t *name,uint32_t len,IfsFsEntryV2 *o)
{
    if(!o || o->structure_bytes<sizeof *o)return IFS_FS_INVALID;
    o->name_bytes=0u;
    if(!o->name || o->name_capacity<=len)return IFS_FS_NO_SPACE;
    copy(o->name,name,len);o->name[len]=0;
    o->name_bytes=len;o->type=n->type==2u?IFS_FS_ENTRY_DIRECTORY:IFS_FS_ENTRY_FILE;
    o->size_bytes=n->size;o->attributes=0;return IFS_FS_OK;
}
static int stat_impl(void *v,const char *path,IfsFsEntryV2 *o)
{
    int rc=usable(v);if(rc!=IFS_FS_OK)return rc;
    Node n;uint8_t raw[I];rc=lookup(&s.h,&s.g,&s.root,path,&n,NULL,raw);
    if(rc!=IFS_FS_OK)return rc;
    const uint8_t *name=(const uint8_t *)path;uint32_t len=1;
    if(!root_path(path)){rc=path_name(path,&name,&len);if(rc!=IFS_FS_OK)return rc;}
    return entry(&n,name,len,o);
}
static int touch_access(uint32_t ino,uint8_t raw[I]);
static int touch_root_access(void)
{
    if(!writable(&s.h)||!s.h.realtime_ns||s.plan)return IFS_FS_OK;
    uint8_t raw[I];int rc=rd(&s.h,inode_at(ROOT),raw,I);
    return rc==IFS_FS_OK?touch_access(ROOT,raw):rc;
}
/* Indexed and handle enumeration share a native directory traversal. */
static int directory_next(uint32_t *position,uint32_t skip,IfsFsEntryV2 *out)
{
    DirCursor cursor={.block=NONE};
    while(*position<s.root.size/D){
        uint8_t e[D],raw[I];int rc=dir_read(&s.h,&s.root,&cursor,(*position)++,e);
        if(rc!=IFS_FS_OK)return rc;
        uint32_t ino=get16(e);
        if(!ino||ino==ROOT)continue;
        if(skip){--skip;continue;}
        Node n;rc=node_read(&s.h,&s.g,ino,&n,raw);
        if(rc==IFS_FS_OK)rc=entry(&n,e+2,namelen(e+2,MAXNAME),out);
        return rc==IFS_FS_OK?touch_root_access():rc;
    }
    int rc=touch_root_access();return rc==IFS_FS_OK?IFS_FS_END:rc;
}
static int list_impl(void *v,const char *path,uint32_t nth,IfsFsEntryV2 *o)
{
    int rc=usable(v);if(rc!=IFS_FS_OK)return rc;
    if(!root_path(path))return IFS_FS_INVALID;
    uint32_t position=0;return directory_next(&position,nth,o);
}
/* Access time is a native inode field. A read-only or clockless host
 * must not fabricate it or mutate the medium. */
static int touch_access(uint32_t ino,uint8_t raw[I])
{
    if(!writable(&s.h)||!s.h.realtime_ns||s.plan)return IFS_FS_OK;
    uint32_t now=timestamp(&s.h);
    if(get32(raw+36)==now)return IFS_FS_OK;
    put32(raw+36,now);s.journal=STATE_RECOVERY_REQUIRED;
    int rc=durable(&s.h,inode_at(ino),raw,I);
    if(rc==IFS_FS_OK)s.journal=STATE_CLEAN;
    return rc;
}
static int read_impl(void *v,const char *path,uint64_t at,void *p,uint32_t n)
{
    int rc=usable(v);if(rc!=IFS_FS_OK)return rc;
    Node f;uint8_t raw[I];rc=lookup(&s.h,&s.g,&s.root,path,&f,NULL,raw);
    if(rc!=IFS_FS_OK)return rc;
    if(f.type!=1u || (!p && n) || at>f.size || n>f.size-at)return IFS_FS_INVALID;
    if(!n)return IFS_FS_OK;
    rc=rd(&s.h,(uint64_t)f.first*B+at,p,n);
    return rc==IFS_FS_OK?touch_access(f.ino,raw):rc;
}
static int metadata_seconds(int64_t nanoseconds,uint32_t *seconds)
{
    if(!seconds || nanoseconds<0 ||
       (uint64_t)nanoseconds/UINT64_C(1000000000)>UINT32_MAX)
        return IFS_FS_INVALID;
    *seconds=(uint32_t)((uint64_t)nanoseconds/UINT64_C(1000000000));
    return IFS_FS_OK;
}
static int metadata_get_impl(void *v,const char *path,IfsFsMetadataV2 *metadata)
{
    int rc=usable(v);if(rc!=IFS_FS_OK)return rc;
    if(!metadata || metadata->structure_bytes<sizeof *metadata)return IFS_FS_INVALID;
    Node node;uint8_t raw[I];
    rc=lookup(&s.h,&s.g,&s.root,path,&node,NULL,raw);
    if(rc!=IFS_FS_OK)return rc;
    *metadata=(IfsFsMetadataV2){
        .structure_bytes=sizeof *metadata,
        .mask=IFS_FS_METADATA_ACCESSED|IFS_FS_METADATA_MODIFIED|
              IFS_FS_METADATA_CHANGED|IFS_FS_METADATA_MODE|
              IFS_FS_METADATA_OWNER|IFS_FS_METADATA_GROUP,
        .accessed_ns=(int64_t)get32(raw+36)*INT64_C(1000000000),
        .modified_ns=(int64_t)get32(raw+40)*INT64_C(1000000000),
        .changed_ns=(int64_t)get32(raw+44)*INT64_C(1000000000),
        /* Native vnode type is authoritative; historical mode words can
         * contain unrelated high bits. Export a canonical Common V2 mode. */
        .mode=(get32(raw+20)&07777u)|(node.type==2u?0040000u:0100000u),
        .owner=get32(raw+24),.group=get32(raw+28)};
    return IFS_FS_OK;
}
static int metadata_set_impl(void *v,const char *path,const IfsFsMetadataV2 *metadata)
{
    int rc=mutate(v,0);if(rc!=IFS_FS_OK)return rc;
    const uint32_t supported=IFS_FS_METADATA_ACCESSED|IFS_FS_METADATA_MODIFIED|
        IFS_FS_METADATA_CHANGED|IFS_FS_METADATA_MODE|
        IFS_FS_METADATA_OWNER|IFS_FS_METADATA_GROUP;
    if(!metadata || metadata->structure_bytes<sizeof *metadata || !metadata->mask ||
       (metadata->mask&~supported))return IFS_FS_INVALID;
    Intent intent={.slot=NONE};Node node;
    rc=lookup(&s.h,&s.g,&s.root,path,&node,NULL,intent.old_inode);
    if(rc!=IFS_FS_OK)return rc;
    copy(intent.new_inode,intent.old_inode,I);intent.inode=node.ino;
    if(metadata->mask&IFS_FS_METADATA_ACCESSED) {
        uint32_t value;rc=metadata_seconds(metadata->accessed_ns,&value);
        if(rc!=IFS_FS_OK)return rc;
        put32(intent.new_inode+36,value);
    }
    if(metadata->mask&IFS_FS_METADATA_MODIFIED) {
        uint32_t value;rc=metadata_seconds(metadata->modified_ns,&value);
        if(rc!=IFS_FS_OK)return rc;
        put32(intent.new_inode+40,value);
    }
    if(metadata->mask&IFS_FS_METADATA_CHANGED) {
        uint32_t value;rc=metadata_seconds(metadata->changed_ns,&value);
        if(rc!=IFS_FS_OK)return rc;
        put32(intent.new_inode+44,value);
    } else if(s.h.realtime_ns)put32(intent.new_inode+44,timestamp(&s.h));
    if(metadata->mask&IFS_FS_METADATA_MODE) {
        uint32_t kind=metadata->mode&0170000u;
        if(kind!=(node.type==2u?0040000u:0100000u))return IFS_FS_INVALID;
        /* Write only meaningful permission and native type bits. */
        put32(intent.new_inode+20,metadata->mode&0177777u);
    }
    if(metadata->mask&IFS_FS_METADATA_OWNER)put32(intent.new_inode+24,metadata->owner);
    if(metadata->mask&IFS_FS_METADATA_GROUP)put32(intent.new_inode+28,metadata->group);
    return commit(&intent);
}
static void set_extent(uint8_t raw[I],uint32_t start,uint32_t size,uint32_t count)
{
    extent_address(raw,start,size,count);
    if(s.h.realtime_ns){uint32_t now=timestamp(&s.h);put32(raw+40,now);put32(raw+44,now);}
}
static void new_extent(uint8_t raw[I],uint32_t start,uint32_t size)
{ set_extent(raw,start,size,size?(size-1u)/B+1u:0u); }
/* Read-only map views may borrow the exclusive mount's validated bitmap.
 * The operation gate prevents concurrent change; release before committing.
 * Nonexclusive readers still obtain a fresh, independently scanned map. */
static void release_map(const uint8_t *map)
{ if(map&&map!=s.allocation_cache)s.h.release(s.h.context,(void *)map); }
static int load_map(const uint8_t **map)
{
    if(s.allocation_cache){*map=s.allocation_cache;return IFS_FS_OK;}
    Node *nodes=s.h.allocate(s.h.context,(MAXINO+1u)*sizeof *nodes);
    if(!nodes)return IFS_FS_NO_MEMORY;
    uint64_t free_count=0;uint8_t *owned=NULL;
    int rc=scan(&s.h,&s.g,nodes,&owned,&free_count);
    s.h.release(s.h.context,nodes);
    if(rc==IFS_FS_OK&&free_count!=s.free_blocks){release_map(owned);return IFS_FS_CORRUPT;}
    *map=owned;return rc;
}
/* One disjoint transfer engine; callers choose logical or allocated length.
 * Native overlapping compaction retains its separate recovery protocol. */
static int copy_verified(const Node *f,uint32_t target,uint64_t bytes)
{
    uint8_t data[4096],verify[4096];
    for(uint64_t at=0;at<bytes;) {
        if(cancelled(&s.h))return IFS_FS_BUSY;
        uint32_t take=bytes-at<sizeof data?(uint32_t)(bytes-at):sizeof data;
        int rc=rd(&s.h,(uint64_t)f->first*B+at,data,take);
        if(rc==IFS_FS_OK)rc=wr(&s.h,(uint64_t)target*B+at,data,take);
        if(rc==IFS_FS_OK)rc=rd(&s.h,(uint64_t)target*B+at,verify,take);
        if(rc!=IFS_FS_OK)return rc;
        if(!eq(data,verify,take))return IFS_FS_CORRUPT;
        at+=take;
    }
    return IFS_FS_OK;
}
/* A native root inode can reserve more blocks than its visible directory.
 * Publish an empty entry before linking a new file. After interruption either
 * the original namespace or the same namespace with one reusable slot exists.
 * If the root must move, its complete contents are staged on a disjoint run. */
static int directory_slot(Intent *entry)
{
    uint32_t visible=s.root.size/D;DirCursor cursor={.block=NONE};
    for(uint32_t i=0;i<visible;++i) {
        if(cancelled(&s.h))return IFS_FS_BUSY;
        int rc=dir_read(&s.h,&s.root,&cursor,i,entry->old_dir);
        if(rc!=IFS_FS_OK)return rc;
        if(!get16(entry->old_dir)){entry->slot=i;return IFS_FS_OK;}
    }
    if(visible>=DIR_LIMIT || s.root.size>UINT32_MAX-D)return IFS_FS_NO_SPACE;
    Intent growth={.inode=ROOT,.slot=NONE};
    Node root;
    int rc=node_read(&s.h,&s.g,ROOT,&root,growth.old_inode);
    if(rc!=IFS_FS_OK)return rc;
    uint32_t size=root.size+D, capacity=blocks(&root), first=root.first;
    uint32_t required=(size-1u)/B+1u;
    if(required>capacity) {
        const uint8_t *map=NULL;
        rc=load_map(&map);
        if(rc!=IFS_FS_OK)return rc;
        if(!range_free(&s.g,map,root.last+1u,required-capacity))
            first=find_run(&s.g,map,s.g.data,required);
        release_map(map);
        if(!first)return IFS_FS_NO_SPACE;
        capacity=required;
    }
    if(first!=root.first) {
        rc=copy_verified(&root,first,root.size);
        if(rc!=IFS_FS_OK)return rc;
    }
    uint64_t end=(uint64_t)first*B+size-1u;
    if(end>UINT32_MAX)return IFS_FS_NO_SPACE;
    zero(entry->old_dir,D);
    rc=durable(&s.h,end+1u-D,entry->old_dir,D);
    if(rc!=IFS_FS_OK)return rc;
    copy(growth.new_inode,growth.old_inode,I);
    extent_address(growth.new_inode,first,size,capacity);
    if(s.h.realtime_ns) {
        uint32_t now=timestamp(&s.h);
        put32(growth.new_inode+40,now);put32(growth.new_inode+44,now);
    }
    rc=commit(&growth);
    if(rc==IFS_FS_OK)entry->slot=visible;
    return rc;
}
/* The 14-byte field need not end in NUL. Short names are padded in the
 * same inode/directory transaction that publishes the reference count. */
static int commit_name(Intent *j,const uint8_t *name,uint32_t len)
{
    if(!valid_name(name,len))return IFS_FS_INVALID;
    put16(j->new_dir,j->inode);
    for(uint32_t i=0;i<MAXNAME;++i)j->new_dir[2u+i]=i<len?name[i]:0;
    return commit(j);
}
static int hardlink_impl(void *v,const char *existing,const char *new_path)
{
    int rc=mutate(v,0);if(rc!=IFS_FS_OK)return rc;
    const uint8_t *name;uint32_t len;
    rc=path_name(new_path,&name,&len);if(rc!=IFS_FS_OK)return rc;
    Node source,destination;Intent j={.slot=NONE};uint8_t raw[I];
    rc=lookup(&s.h,&s.g,&s.root,existing,&source,NULL,j.old_inode);
    if(rc!=IFS_FS_OK)return rc;
    if(source.ino==ROOT)return IFS_FS_ACCESS;
    rc=lookup(&s.h,&s.g,&s.root,new_path,&destination,NULL,raw);
    if(rc==IFS_FS_OK)return IFS_FS_EXISTS;
    if(rc!=IFS_FS_NOT_FOUND)return rc;
    if(source.links==UINT32_MAX)return IFS_FS_NO_SPACE;
    rc=directory_slot(&j);if(rc!=IFS_FS_OK)return rc;
    j.inode=source.ino;copy(j.new_inode,j.old_inode,I);
    put32(j.new_inode+32,source.links+1);
    if(s.h.realtime_ns)put32(j.new_inode+44,timestamp(&s.h));
    return commit_name(&j,name,len);
}
static int create_impl(void *v,const char *path,uint32_t type)
{
    int rc=mutate(v,0);if(rc!=IFS_FS_OK)return rc;
    if(type!=IFS_FS_ENTRY_FILE)return IFS_FS_UNSUPPORTED;
    const uint8_t *name;uint32_t len;
    rc=path_name(path,&name,&len);if(rc!=IFS_FS_OK)return rc;
    Node f;uint8_t raw[I];
    rc=lookup(&s.h,&s.g,&s.root,path,&f,NULL,raw);
    if(rc==IFS_FS_OK)return IFS_FS_EXISTS;
    if(rc!=IFS_FS_NOT_FOUND)return rc;
    Intent j={0};j.slot=NONE;
    for(uint32_t i=ROOT+1u;i<=s.g.maxino;++i) {
        rc=rd(&s.h,inode_at(i),j.old_inode,I);if(rc!=IFS_FS_OK)return rc;
        if(!get16(j.old_inode)){j.inode=i;break;}
    }
    if(!j.inode)return IFS_FS_NO_SPACE;
    rc=directory_slot(&j);if(rc!=IFS_FS_OK)return rc;
    put16(j.new_inode,j.inode);put32(j.new_inode+16,1u);
    put32(j.new_inode+20,0100644u);put32(j.new_inode+32,1u);
    new_extent(j.new_inode,0,0);
    if(s.h.realtime_ns)put32(j.new_inode+36,timestamp(&s.h));
    return commit_name(&j,name,len);
}
/* The allocator uses the same native compaction engine as DEFRAG.
 * No consumer-specific or duplicate filesystem implementation. */
static int plan_impl(void *,const char *,uint32_t,void **);
static int execute_impl(void *,void *,uint64_t *);
static int verify_impl(void *,void *);
static int compact_now(void *v)
{
    void *p=NULL;uint64_t moved=0;int rc=plan_impl(v,"/",0,&p);
    if(rc!=IFS_FS_OK)return rc;
    rc=execute_impl(v,p,&moved);
    if(rc==IFS_FS_OK)rc=verify_impl(v,p);
    drop_plan();return rc;
}
/* The original compaction heuristic applies when a large extent is freed
 * immediately before the only remaining small final file. */
static int compact_released(void *v,const Node *f)
{
    if(blocks(f)<500u)return IFS_FS_OK;
    Node next={0};unsigned following=0;
    for(uint32_t ino=ROOT;ino<=s.g.maxino;++ino){
        Node peer;uint8_t raw[I];int rc=node_read(&s.h,&s.g,ino,&peer,raw);
        if(rc==IFS_FS_NOT_FOUND)continue;
        if(rc!=IFS_FS_OK)return rc;
        if(peer.first>f->last){next=peer;++following;}
    }
    return following==1u&&next.first==f->last+1u&&blocks(&next)<=10u?compact_now(v):IFS_FS_OK;
}
static int remove_impl(void *v,const char *path)
{
    int rc=mutate(v,0);if(rc!=IFS_FS_OK)return rc;
    if(root_path(path))return IFS_FS_ACCESS;
    Intent j={0};Node f;
    rc=lookup(&s.h,&s.g,&s.root,path,&f,&j.slot,j.old_inode);
    if(rc!=IFS_FS_OK)return rc;
    const int deferred=f.links==1u&&inode_open(f.ino);
    j.inode=f.ino;
    rc=rd(&s.h,dir_at(&s.root,j.slot),j.old_dir,D);if(rc!=IFS_FS_OK)return rc;
    if(f.links>1u||deferred){
        copy(j.new_inode,j.old_inode,I);put32(j.new_inode+32,f.links-1u);
        if(s.h.realtime_ns)put32(j.new_inode+44,timestamp(&s.h));
    }
    rc=commit(&j);if(rc!=IFS_FS_OK)return rc;
    /* Original SCO heuristic: reclaim a large gap followed only by a
     * small final file. The unlink is already durable before compaction. */
    return f.links==1u&&!deferred?compact_released(v,&f):IFS_FS_OK;
}
static int rename_impl(void *v,const char *oldpath,const char *newpath)
{
    int rc=mutate(v,0);if(rc!=IFS_FS_OK)return rc;
    if(root_path(oldpath))return IFS_FS_ACCESS;
    const uint8_t *name;uint32_t len;
    rc=path_name(newpath,&name,&len);if(rc!=IFS_FS_OK)return rc;
    Intent j={0};Node f,dest;uint8_t raw[I];
    rc=lookup(&s.h,&s.g,&s.root,oldpath,&f,&j.slot,j.old_inode);
    if(rc!=IFS_FS_OK)return rc;
    rc=lookup(&s.h,&s.g,&s.root,newpath,&dest,NULL,raw);
    if(rc==IFS_FS_OK){
        if(dest.ino==f.ino)return IFS_FS_OK;
        /* Original BFS removes an existing target before renaming. The
         * target's open handles retain their inode until final close. */
        rc=remove_impl(v,newpath);if(rc!=IFS_FS_OK)return rc;
        rc=lookup(&s.h,&s.g,&s.root,oldpath,&f,&j.slot,j.old_inode);
        if(rc!=IFS_FS_OK)return rc;
    }else if(rc!=IFS_FS_NOT_FOUND)return rc;
    j.inode=f.ino;copy(j.new_inode,j.old_inode,I);
    if(s.h.realtime_ns)put32(j.new_inode+44,timestamp(&s.h));
    rc=rd(&s.h,dir_at(&s.root,j.slot),j.old_dir,D);if(rc!=IFS_FS_OK)return rc;
    return commit_name(&j,name,len);
}
/* Prefer copy-on-write when space permits. Native BFS also permits
 * overwriting existing blocks on a full volume, without relocation. */
static int zero_payload(uint32_t target,uint64_t at,uint32_t length)
{
    uint8_t buffer[4096]={0};
    while(length) {
        if(cancelled(&s.h))return IFS_FS_BUSY;
        uint32_t take=length<sizeof buffer?length:sizeof buffer;
        int rc=wr(&s.h,(uint64_t)target*B+at,buffer,take);
        if(rc!=IFS_FS_OK)return rc;
        length-=take;at+=take;
    }
    return IFS_FS_OK;
}
static int write_inode(void *v,uint32_t inode,uint64_t at,const void *p,
                       uint32_t n,int zeros)
{
    int rc=mutate(v,0);if(rc!=IFS_FS_OK)return rc;
    Node f;Intent j={0};j.slot=NONE;
    if((!p&&n&&!zeros)||at>UINT32_MAX-n)return IFS_FS_INVALID;
    uint32_t end=(uint32_t)(at+n),size=0,count=0,target=0,allocated=0;
    for(unsigned attempt=0;;++attempt){
        /* Compaction can relocate the file, so reload its actual inode. */
        rc=node_read(&s.h,&s.g,inode,&f,j.old_inode);if(rc!=IFS_FS_OK)return rc;
        if(f.type!=1u)return IFS_FS_INVALID;
        if(!n)return IFS_FS_OK;
        size=end>f.size?end:f.size;count=(size-1u)/B+1u;
        const uint8_t *map=NULL;rc=load_map(&map);if(rc!=IFS_FS_OK)return rc;
        uint32_t oldcount=blocks(&f);
        int extend=f.first&&(count<=oldcount||
            range_free(&s.g,map,f.first+oldcount,count-oldcount));
        if(at>=f.size&&extend)target=f.first;
        else target=find_run(&s.g,map,s.g.data,count);
        /* A full or fragmented volume must still permit an overwrite
         * of existing native blocks, and adjacent native growth. */
        if(!target&&extend)target=f.first;
        release_map(map);
        if(target){allocated=target==f.first&&oldcount>count?oldcount:count;break;}
        if(s.free_blocks+(uint64_t)oldcount<count||attempt>=2u)return IFS_FS_NO_SPACE;
        if(!attempt){rc=compact_now(v);if(rc!=IFS_FS_OK)return rc;continue;}
        /* The canonical algorithm needs scratch space for the OLD extent,
         * not the entire enlarged file. Move it to the free tail, pack the
         * remaining gap, then grow at the end. Preserve all allocated bytes. */
        if(!oldcount||s.free_blocks<oldcount)return IFS_FS_NO_SPACE;
        uint32_t scratch=s.g.total-(uint32_t)s.free_blocks;
        rc=load_map(&map);if(rc!=IFS_FS_OK)return rc;
        int tail_free=range_free(&s.g,map,scratch,oldcount);
        release_map(map);if(!tail_free)return IFS_FS_NO_SPACE;
        rc=copy_verified(&f,scratch,(uint64_t)oldcount*B);if(rc==IFS_FS_OK)rc=barrier(&s.h);
        if(rc!=IFS_FS_OK)return rc;
        j.inode=f.ino;copy(j.new_inode,j.old_inode,I);
        extent_address(j.new_inode,scratch,f.size,oldcount);
        rc=commit(&j);if(rc!=IFS_FS_OK)return rc;
        rc=compact_now(v);if(rc!=IFS_FS_OK)return rc;
    }
    if((uint64_t)target*B+size-1u>UINT32_MAX)return IFS_FS_NO_SPACE;
    if(f.first && target!=f.first){rc=copy_verified(&f,target,f.size);if(rc!=IFS_FS_OK)return rc;}
    if(at>f.size) {
        rc=zero_payload(target,f.size,(uint32_t)(at-f.size));
        if(rc!=IFS_FS_OK)return rc;
    }
    if(zeros)rc=zero_payload(target,at,n);
    else {
        rc=wr(&s.h,(uint64_t)target*B+at,p,n);if(rc!=IFS_FS_OK)return rc;
    }
    if(rc!=IFS_FS_OK)return rc;
    rc=barrier(&s.h);if(rc!=IFS_FS_OK)return rc;
    j.inode=f.ino;copy(j.new_inode,j.old_inode,I);set_extent(j.new_inode,target,size,allocated);
    return commit(&j);
}
static int write_impl(void *v,const char *path,uint64_t at,const void *p,
                      uint32_t n,int zeros)
{
    int rc=usable(v);if(rc!=IFS_FS_OK)return rc;
    Node file;uint8_t raw[I];
    rc=lookup(&s.h,&s.g,&s.root,path,&file,NULL,raw);
    return rc==IFS_FS_OK?write_inode(v,file.ino,at,p,n,zeros):rc;
}
static int truncate_inode(void *v,uint32_t inode,uint64_t bytes)
{
    int rc=mutate(v,0);if(rc!=IFS_FS_OK)return rc;
    if(bytes>UINT32_MAX)return IFS_FS_INVALID;
    Node f;Intent j={0};j.slot=NONE;
    rc=node_read(&s.h,&s.g,inode,&f,j.old_inode);
    if(rc!=IFS_FS_OK)return rc;
    if(f.type!=1u)return IFS_FS_INVALID;
    if(bytes==f.size)return IFS_FS_OK;
    if(bytes>f.size)return write_inode(v,inode,f.size,NULL,(uint32_t)(bytes-f.size),1);
    j.inode=f.ino;copy(j.new_inode,j.old_inode,I);
    new_extent(j.new_inode,bytes?f.first:0u,(uint32_t)bytes);
    rc=commit(&j);if(rc!=IFS_FS_OK)return rc;
    return bytes==0?compact_released(v,&f):IFS_FS_OK;
}
static int truncate_impl(void *v,const char *path,uint64_t bytes)
{
    int rc=usable(v);if(rc!=IFS_FS_OK)return rc;
    Node file;uint8_t raw[I];
    rc=lookup(&s.h,&s.g,&s.root,path,&file,NULL,raw);
    return rc==IFS_FS_OK?truncate_inode(v,file.ino,bytes):rc;
}
static int map_impl(void *v,const char *path,uint64_t first,IfsFsExtentV2 *out,
                    uint32_t cap,uint32_t *written)
{
    if(!written)return IFS_FS_INVALID;
    *written=0;
    int rc=usable(v);if(rc!=IFS_FS_OK)return rc;
    if(!out || !cap)return IFS_FS_INVALID;
    Node f;uint8_t raw[I];
    /* The root is a real, contiguous directory extent. It is not a
     * directory entry in its own namespace and must not use file lookup. */
    if(root_path(path))f=s.root;
    else {rc=lookup(&s.h,&s.g,&s.root,path,&f,NULL,raw);if(rc!=IFS_FS_OK)return rc;}
    if(first || !f.size)return IFS_FS_END;
    *out=(IfsFsExtentV2){.physical_offset=(uint64_t)f.first*B,.length=f.size};
    *written=1u;return IFS_FS_OK;
}
/* BFS has no separate free-space bitmap: its native allocator validates
 * the complete inode table and namespace, and builds the exact ownership
 * map from the format's contiguous inode extents. Reuse that same checked
 * inventory rather than assuming holes between visible regular files. */
static int allocation_impl(void *v,uint64_t first,IfsFsAllocationRangeV2 *out,
                           uint32_t capacity,uint32_t *written)
{
    if(!written)return IFS_FS_INVALID;
    *written=0u;
    int rc=usable(v);if(rc!=IFS_FS_OK)return rc;
    if(!out || !capacity || capacity>64u || first>s.h.volume_bytes)
        return IFS_FS_INVALID;
    const uint8_t *bitmap=NULL;rc=load_map(&bitmap);
    if(rc!=IFS_FS_OK)goto done;
    if(first==s.h.volume_bytes){rc=IFS_FS_END;goto done;}
    IfsFsAllocationRangeV2 page[64]={{0}};
    uint64_t at=first;uint32_t count=0u,scanned=0u;
    while(at<s.h.volume_bytes && scanned<65536u) {
        if(cancelled(&s.h)){rc=IFS_FS_BUSY;goto done;}
        uint64_t block=at/B,end;uint32_t state;
        if(block<s.g.data){state=IFS_FS_SPACE_RESERVED;end=(uint64_t)s.g.data*B;}
        else if(block>=s.g.total){state=IFS_FS_SPACE_RESERVED;end=s.h.volume_bytes;}
        else {
            state=bit(bitmap,(uint32_t)block)?IFS_FS_SPACE_ALLOCATED:IFS_FS_SPACE_FREE;
            end=(block+1u)*B;
        }
        if(count && page[count-1u].state==state)page[count-1u].length+=end-at;
        else {
            if(count==capacity)break;
            page[count++]=(IfsFsAllocationRangeV2){
                .physical_offset=at,.length=end-at,.state=state};
        }
        at=end;++scanned;
    }
    copy(out,page,count*sizeof *page);*written=count;rc=IFS_FS_OK;
done:
    release_map(bitmap);
    return rc;
}
static int allocation(void *v,uint64_t first,IfsFsAllocationRangeV2 *out,
                      uint32_t capacity,uint32_t *written)
{
    if(written)*written=0u;
    if(!enter())return IFS_FS_BUSY;
    /* Select the mounted volume under the same gate as other V2 callbacks.
     * Allocation enumeration must not use a stale or absent session. */
    SessionRecord *record=find_session(v);
    if(!record)return leave(IFS_FS_INVALID);
    current=&record->value;
    int rc=allocation_impl(v,first,out,capacity,written);
    current=NULL;
    return leave(rc);
}
static int plan_impl(void *v,const char *path,uint32_t policy,void **out)
{
    if(!out)return IFS_FS_INVALID;
    *out=NULL;
    int rc=usable(v);if(rc!=IFS_FS_OK)return rc;
    if(!path || (policy!=0u && policy!=10u))return IFS_FS_INVALID;
    if(s.plan || s.plan_generation==UINTPTR_MAX)return IFS_FS_BUSY;
    Node *nodes=s.h.allocate(s.h.context,(MAXINO+1u)*sizeof *nodes);
    Plan *p=NULL;uint8_t *map=NULL;
    if(!nodes){rc=IFS_FS_NO_MEMORY;goto done;}
    uint64_t free_count;
    rc=scan(&s.h,&s.g,nodes,&map,&free_count);if(rc!=IFS_FS_OK)goto done;
    uint32_t selected=0u;
    if(!root_path(path)) {
        Node n;uint8_t raw[I];rc=lookup(&s.h,&s.g,&s.root,path,&n,NULL,raw);
        if(rc!=IFS_FS_OK)goto done;
        if(n.type!=1u){rc=IFS_FS_INVALID;goto done;}
        selected=n.ino;
    }
    uint32_t order[MAXINO],nfiles=0;
    for(uint32_t ino=ROOT;ino<=s.g.maxino;++ino) {
        Node *n=&nodes[ino];
        if(!n->ino || !n->size || (selected && selected!=ino))continue;
        uint32_t j=nfiles++;
        while(j && nodes[order[j-1u]].first>n->first){order[j]=order[j-1u];--j;}
        order[j]=ino;
    }
    size_t slots=(size_t)nfiles*(policy && !selected?2u:1u);
    p=s.h.allocate(s.h.context,sizeof(*p)+slots*sizeof(*p->move));
    if(!p){rc=IFS_FS_NO_MEMORY;goto done;}
    zero(p,sizeof *p);
    uint32_t cursor=s.g.data;
    if(policy && !selected) {
        /* Make a single reusable workspace on crowded media. The
         * downward phase uses the original BFS resumable sanity words.
         * Do not relocate the preallocated directory for file growth. */
        uint64_t need=0;
        int ready=1;
        for(uint32_t i=0;i<nfiles;i++){
            Node *n=&nodes[order[i]];
            if(n->ino==ROOT)continue;
            uint32_t gap=(blocks(n)+9u)/10u;
            need+=gap;
            if(!range_free(&s.g,map,n->last+1u,gap))ready=0;
        }
        if(need>free_count){rc=IFS_FS_NO_SPACE;goto done;}
        if(ready)nfiles=0;
        cursor=s.root.last+1u;
        /* Compact holes when there is insufficient workspace to copy
         * the entire set. Plan all movements before changing media. */
        uint64_t occupied=(uint64_t)s.g.total-s.g.data-free_count;
        if(free_count<occupied+need){
            for(uint32_t i=0;i<nfiles;++i){
                Node *n=&nodes[order[i]];
                if(n->ino==ROOT)continue;
                uint32_t count=blocks(n);
                if(n->first<cursor){rc=IFS_FS_UNSUPPORTED;goto done;}
                if(n->first!=cursor){
                    range_set(map,n->first,count,0);
                    if(!range_free(&s.g,map,cursor,count)){rc=IFS_FS_CORRUPT;goto done;}
                    range_set(map,cursor,count,1);
                    p->move[p->files++]=(Relocation){n->ino,n->first,cursor,count,n->size,0};
                    n->first=cursor;n->last=cursor+count-1u;
                }
                cursor+=count;
            }
        }
        p->placements=p->files;
        /* Allocate larger runs first. Later steps can reuse space
         * released by earlier completed moves, except their growth gaps. */
        for(uint32_t i=1;i<nfiles;i++){
            uint32_t id=order[i],j=i;
            while(j && blocks(&nodes[order[j-1u]])<blocks(&nodes[id])){
                order[j]=order[j-1u];--j;
            }
            order[j]=id;
        }
        cursor=s.root.last+1u;
    }
    for(uint32_t i=0;i<nfiles;++i) {
        if(cancelled(&s.h)){rc=IFS_FS_BUSY;goto done;}
        Node *n=&nodes[order[i]];uint32_t count=blocks(n),target=n->first;
        uint32_t reserve=policy?(count+9u)/10u:0u;
        if(policy) {
            if(!selected && n->ino==ROOT)continue;
            if(range_free(&s.g,map,n->last+1u,reserve))target=n->first;
            else target=find_run(&s.g,map,cursor,count+reserve);
            if(!target){rc=IFS_FS_NO_SPACE;goto done;}
            range_set(map,n->first,count,0);range_set(map,target,count+reserve,1);
            /* The search restarts at the data area after each release. */
        } else if(!selected) {
            target=cursor;
            if(target>n->first || count>s.g.total-target){rc=IFS_FS_CORRUPT;goto done;}
            if(target!=n->first) {
                /* Native compaction supports overlapping downward moves;
                 * only the part preceding the old extent must be free. */
                range_set(map,n->first,count,0);
                if(!range_free(&s.g,map,target,count)){rc=IFS_FS_CORRUPT;goto done;}
                range_set(map,target,count,1);
            }
            cursor=target+count;
        }
        /* A single ordinary file is intrinsically contiguous. Whole
         * volume ordinary policy is what eliminates inter-file gaps. */
        p->move[p->files++]=(Relocation){n->ino,n->first,target,count,n->size,reserve};
    }
    s.plan=p;s.plan_token=++s.plan_generation;
    *out=(void *)s.plan_token;p=NULL;rc=IFS_FS_OK;
done:
    if(map)release_map(map);
    if(nodes)s.h.release(s.h.context,nodes);
    if(p)s.h.release(s.h.context,p);
    return rc;
}
static Plan *getplan(void *v,void *p)
{ return live(v) && p && (uintptr_t)p==s.plan_token?s.plan:NULL; }
static int execute_impl(void *v,void *token,uint64_t *moved)
{
    if(!moved)return IFS_FS_INVALID;
    *moved=0;
    int rc=mutate(v,1);if(rc!=IFS_FS_OK)return rc;
    Plan *p=getplan(v,token);if(!p || p->executed)return IFS_FS_INVALID;
    for(uint32_t i=0;i<p->files;++i) {
        const Relocation *step=&p->move[i];
        if(step->from==step->target)continue;
        if(cancelled(&s.h))return IFS_FS_BUSY;
        Node f;Intent j={0};j.slot=NONE;
        rc=node_read(&s.h,&s.g,step->ino,&f,j.old_inode);
        if(rc!=IFS_FS_OK)return rc;
        if(f.first!=step->from || blocks(&f)!=step->count || f.size!=step->size)return IFS_FS_CORRUPT;
        const uint8_t *map=NULL;rc=load_map(&map);if(rc!=IFS_FS_OK)return rc;
        /* For an overlapping downward move, only the source's own blocks
         * may be occupied. Check without mutating the borrowed bitmap. */
        uint32_t target=step->target,count=step->count;
        int free=target>=s.g.data&&target<s.g.total&&count<=s.g.total-target;
        for(uint32_t k=0;free&&k<count;k++){
            uint32_t block=target+k;
            if(bit(map,block)&&!(target<step->from&&block>=f.first&&block<=f.last))free=0;
        }
        release_map(map);
        if(!free)return IFS_FS_CORRUPT;
        if(step->target<step->from) {
            s.journal=STATE_RECOVERY_REQUIRED;
            rc=native_shift(&s.h,&s.g,&f,j.old_inode,step->from,step->target);
            if(rc==IFS_FS_OK)rc=refresh();
            if(rc!=IFS_FS_OK)return rc;
            s.journal=STATE_CLEAN;*moved+=f.size;continue;
        }
        rc=copy_verified(&f,step->target,(uint64_t)step->count*B);
        if(rc==IFS_FS_OK)rc=barrier(&s.h);
        if(rc!=IFS_FS_OK)return rc;
        j.inode=f.ino;copy(j.new_inode,j.old_inode,I);
        /* Relocation changes physical addresses, not file timestamps. */
        extent_address(j.new_inode,step->target,f.size,step->count);
        rc=commit(&j);if(rc!=IFS_FS_OK)return rc;
        *moved+=f.size;
    }
    p->executed=1u;return IFS_FS_OK;
}
static int verify_impl(void *v,void *token)
{
    int rc=usable(v);if(rc!=IFS_FS_OK)return rc;
    Plan *p=getplan(v,token);if(!p || !p->executed)return IFS_FS_INVALID;
    const uint8_t *map=NULL;rc=load_map(&map);if(rc!=IFS_FS_OK)return rc;
    for(uint32_t i=p->placements;i<p->files;++i) {
        const Relocation *e=&p->move[i];Node f;uint8_t raw[I];
        rc=node_read(&s.h,&s.g,e->ino,&f,raw);
        if(rc!=IFS_FS_OK)break;
        if(f.first!=e->target || f.size!=e->size || blocks(&f)!=e->count ||
           (e->reserve && !range_free(&s.g,map,e->target+e->count,e->reserve))){
            rc=IFS_FS_CORRUPT;break;
        }
    }
    release_map(map);return rc;
}
static int recover_impl(void *v,uint32_t flags,uint64_t *repaired)
{
    if(!repaired)return IFS_FS_INVALID;
    *repaired=0;
    if(!live(v) || flags)return IFS_FS_INVALID;
    if(!writable(&s.h))return IFS_FS_ACCESS;
    if(s.plan)return IFS_FS_BUSY;
    Geometry g;int rc=clean_geometry(&s.h,&g,&s.recovered);
    if(rc!=IFS_FS_OK)return rc;
    s.g=g;rc=refresh_media(&s.recovered);if(rc!=IFS_FS_OK)return rc;
    rc=barrier(&s.h);if(rc!=IFS_FS_OK)return rc;
    s.journal=STATE_CLEAN;*repaired=s.recovered;s.recovered=0;return IFS_FS_OK;
}
static int query_impl(void *v,IfsFsVolumeInfoV2 *o)
{
    int rc=usable(v);if(rc!=IFS_FS_OK)return rc;
    if(!o || o->structure_bytes<sizeof *o)return IFS_FS_INVALID;
    info(o);return IFS_FS_OK;
}
static int inode_counts_impl(void *v,uint64_t *total,uint64_t *available)
{
    if(!total||!available)return IFS_FS_INVALID;
    *total=*available=0;int rc=usable(v);if(rc!=IFS_FS_OK)return rc;
    *total=s.g.maxino-ROOT+1u;*available=s.free_inodes;return IFS_FS_OK;
}
/* Independent six-byte name and label fields share the same mechanics. */
static int text_field_get(void *v,uint32_t offset,char *name,uint32_t cap,uint32_t *n)
{
    if(!n)return IFS_FS_INVALID;
    *n=0;int rc=usable(v);if(rc!=IFS_FS_OK)return rc;
    uint8_t raw[B];rc=rd(&s.h,0,raw,B);if(rc!=IFS_FS_OK)return rc;
    uint32_t len=namelen(raw+offset,6u);
    if(!name||cap<=len)return IFS_FS_NO_SPACE;
    copy(name,raw+offset,len);name[len]=0;*n=len;return IFS_FS_OK;
}
static int text_field_set(void *v,uint32_t offset,uint32_t kind,const char *name)
{
    int rc=mutate(v,0);if(rc!=IFS_FS_OK)return rc;
    if(!name)return IFS_FS_INVALID;
    uint32_t len=namelen((const uint8_t *)name,7u);
    if(len>6u)return IFS_FS_INVALID;
    uint8_t raw[B];rc=rd(&s.h,0,raw,B);if(rc!=IFS_FS_OK)return rc;
    Intent j={.slot=NONE,.kind=kind};
    copy(j.old_super,raw+offset,6);copy(j.new_super,name,len);
    return eq(j.old_super,j.new_super,6)?IFS_FS_OK:commit(&j);
}
static int resize_impl(void *v,uint64_t bytes,uint32_t flags)
{
    int rc=mutate(v,0);if(rc!=IFS_FS_OK)return rc;
    if(flags || bytes%B || bytes<=(uint64_t)s.g.data*B ||
       bytes>s.h.volume_bytes || bytes>NATIVE_MAX_BYTES)
        return IFS_FS_INVALID;
    const uint32_t total=(uint32_t)(bytes/B);
    if(total==s.g.total)return IFS_FS_OK;
    if(total<s.g.total) {
        const uint8_t *map=NULL;rc=load_map(&map);if(rc!=IFS_FS_OK)return rc;
        for(uint32_t block=total;block<s.g.total;++block)
            if(bit(map,block)){rc=IFS_FS_NO_SPACE;break;}
        release_map(map);
        if(rc!=IFS_FS_OK)return rc;
    }
    Intent intent={.slot=NONE,.kind=2u};
    put32(intent.old_super,(uint32_t)(s.g.bytes-1u));
    put32(intent.new_super,(uint32_t)(bytes-1u));
    /* commit reloads the published geometry before scanning allocations. */
    return commit(&intent);
}
static int check_impl(void *v,uint32_t flags,uint64_t *errors)
{
    if(!errors)return IFS_FS_INVALID;
    *errors=0;
    int rc=usable(v);if(rc!=IFS_FS_OK)return rc;
    if(flags)return IFS_FS_INVALID;
    /* An integrity check always independently reads the real medium. */
    Node *nodes=s.h.allocate(s.h.context,(MAXINO+1u)*sizeof *nodes);
    if(!nodes)return IFS_FS_NO_MEMORY;
    uint8_t *map=NULL;uint64_t free_count=0;
    rc=scan(&s.h,&s.g,nodes,&map,&free_count);
    if(rc==IFS_FS_OK&&(free_count!=s.free_blocks||
        (s.allocation_cache&&!eq(map,s.allocation_cache,s.g.total/8u+1u))))rc=IFS_FS_CORRUPT;
    if(map)release_map(map);
    s.h.release(s.h.context,nodes);
    if(rc==IFS_FS_CORRUPT){*errors=1u;return IFS_FS_OK;}
    return rc;
}
static int trim_impl(void *v,uint64_t offset,uint64_t length)
{
    int rc=mutate(v,0);if(rc!=IFS_FS_OK)return rc;
    if(!(s.h.capabilities&IFS_FS_HOST_DISCARD))return IFS_FS_UNSUPPORTED;
    if(!length || offset%B || length%B || offset<(uint64_t)s.g.data*B ||
       offset>=s.g.bytes || length>s.g.bytes-offset)return IFS_FS_INVALID;
    const uint8_t *map=NULL;rc=load_map(&map);if(rc!=IFS_FS_OK)return rc;
    uint32_t first=(uint32_t)(offset/B),count=(uint32_t)(length/B);
    for(uint32_t block=0;block<count;++block)
        if(bit(map,first+block)){rc=IFS_FS_ACCESS;break;}
    release_map(map);
    if(rc!=IFS_FS_OK)return rc;
    if(cancelled(&s.h))return IFS_FS_BUSY;
    if(s.h.discard(s.h.context,offset,length)!=0)return IFS_FS_IO_ERROR;
    return barrier(&s.h);
}
static int format_native(const IfsFsHostRuntimeV2 *h,uint32_t variant,
                         const char *label,uint32_t flags,uint32_t inodes,const char *name)
{
    if(!ifs_fs_host_v2_valid(h))return IFS_FS_INVALID;
    if(!writable(h))return IFS_FS_ACCESS;
    if((variant!=0u && variant!=1u) || flags)return IFS_FS_UNSUPPORTED;
    uint32_t len=0u;
    if(label){while(len<=6u && label[len])++len;if(len>6u)return IFS_FS_INVALID;}
    if(!inodes){uint64_t suggested=h->volume_bytes/B/100u;
        inodes=suggested>NATIVE_INODES?NATIVE_INODES:suggested?(uint32_t)suggested:1u;}
    if(inodes>NATIVE_INODES)return IFS_FS_INVALID;
    if(!name)name="BFS";
    uint32_t namelen=0u;while(namelen<=6u&&name[namelen])++namelen;
    if(namelen>6u)return IFS_FS_INVALID;
    const uint32_t start=B+inodes*I,data=(start+B-1u)/B;
    if(h->volume_bytes%B || h->volume_bytes>NATIVE_MAX_BYTES ||
       h->volume_bytes/B<data+2u*ROOT_BLOCKS)return IFS_FS_UNSUPPORTED;
    Geometry g={data,(uint32_t)(h->volume_bytes/B),inodes+ROOT-1u,h->volume_bytes};
    uint8_t raw[B]={0};
    int rc=durable(h,0,raw,B);if(rc!=IFS_FS_OK)return rc;
    for(uint32_t i=1u;i<data+ROOT_BLOCKS;++i) {
        if(cancelled(h))return IFS_FS_BUSY;
        zero(raw,B);
        if(i==1u) {
            /* SCO mkfs reserves the full directory extent but exposes
             * only dot and dot-dot as logical directory contents. */
            put16(raw,ROOT);extent_address(raw,data,2u*D,ROOT_BLOCKS);
            put32(raw+16,2u);put32(raw+20,0040755u);put32(raw+28,1u);put32(raw+32,2u);
            if(h->realtime_ns){uint32_t now=timestamp(h);
                put32(raw+36,now);put32(raw+40,now);put32(raw+44,now);}
        } else if(i==data) {
            put16(raw,ROOT);raw[2]='.';
            put16(raw+D,ROOT);raw[D+2]='.';raw[D+3]='.';
        }
        rc=wr(h,(uint64_t)i*B,raw,B);if(rc!=IFS_FS_OK)return rc;
    }
    rc=barrier(h);if(rc!=IFS_FS_OK)return rc;
    zero(raw,B);put32(raw,MAGIC);put32(raw+4,start);
    put32(raw+8,(uint32_t)(g.bytes-1u));
    copy(raw+28,name,namelen);if(label)copy(raw+34,label,len);
    /* Native clean sanity words; no persistent IFSBFS2 record in padding. */
    for(uint32_t i=12u;i<=24u;i+=4u)put32(raw+i,NONE);
    rc=durable(h,0,raw,B);if(rc!=IFS_FS_OK)return rc;
    uint32_t observed=0;
    return probe_impl(h,&observed)==IFS_FS_OK && observed==1u?IFS_FS_OK:IFS_FS_CORRUPT;
}
static int format_impl(const IfsFsHostRuntimeV2 *h,uint32_t variant,const char *label,uint32_t flags)
{ return format_native(h,variant,label,flags,0,NULL); }
static int format_options_impl(const IfsFsHostRuntimeV2 *h,const IfsFsFormatRequestV2 *r)
{
    if(!r||r->structure_bytes<sizeof *r)return IFS_FS_INVALID;
    return format_native(h,r->variant,r->label,r->flags,r->inode_count,r->filesystem_name);
}
static int open_state(uint32_t inode,uint32_t flags,uint32_t directory,void **out)
{
    if(!out)return IFS_FS_INVALID;
    *out=NULL;
    if(handle_generation==UINTPTR_MAX)return IFS_FS_NO_SPACE;
    OpenState *state=s.h.allocate(s.h.context,sizeof *state);
    if(!state)return IFS_FS_NO_MEMORY;
    *state=(OpenState){.token=++handle_generation,.inode=inode,.flags=flags,
                       .directory=directory,.next=s.open};
    s.open=state;*out=(void *)state->token;
    return IFS_FS_OK;
}
static int open_impl(void *v,const char *path,uint32_t flags,void **out)
{
    int rc=usable(v);if(rc!=IFS_FS_OK)return rc;
    if(!ifs_fs_open_flags_valid(flags) || !out)return IFS_FS_INVALID;
    if((flags&IFS_FS_OPEN_WRITE) && !writable(&s.h))return IFS_FS_ACCESS;
    Node file;uint8_t raw[I];
    rc=lookup(&s.h,&s.g,&s.root,path,&file,NULL,raw);
    if(rc==IFS_FS_OK && (flags&(IFS_FS_OPEN_CREATE|IFS_FS_OPEN_EXCLUSIVE))==
                         (IFS_FS_OPEN_CREATE|IFS_FS_OPEN_EXCLUSIVE))
        return IFS_FS_EXISTS;
    if(rc==IFS_FS_NOT_FOUND && (flags&IFS_FS_OPEN_CREATE)) {
        rc=create_impl(v,path,IFS_FS_ENTRY_FILE);
        if(rc==IFS_FS_OK)rc=lookup(&s.h,&s.g,&s.root,path,&file,NULL,raw);
    }
    if(rc!=IFS_FS_OK)return rc;
    if(file.type!=1u)return IFS_FS_INVALID;
    if(flags&IFS_FS_OPEN_TRUNCATE) {
        rc=truncate_inode(v,file.ino,0);
        if(rc!=IFS_FS_OK)return rc;
    }
    return open_state(file.ino,flags,0,out);
}
static int close_state(void *token,uint32_t directory)
{
    OpenState **link=&s.open;
    while(*link && ((*link)->token!=(uintptr_t)token ||
                    (*link)->directory!=directory))link=&(*link)->next;
    if(!*link)return IFS_FS_INVALID;
    OpenState *state=*link;uint32_t ino=state->inode;
    /* Reclaim only on the last open handle, without reusing an inode
     * that a surviving handle still references. A failed close leaves
     * recovery to the normal native orphan scan. */
    int rc=IFS_FS_OK;
    if(!directory&&!pending(s.journal)){
        Node n;Intent j={.inode=ino,.slot=NONE};
        rc=node_read(&s.h,&s.g,ino,&n,j.old_inode);
        if(rc==IFS_FS_OK&&!n.links){
            int other=0;
            for(OpenState *o=s.open;o;o=o->next)
                if(o!=state&&!o->directory&&o->inode==ino){other=1;break;}
            if(!other){if(s.plan)return IFS_FS_BUSY;rc=commit(&j);}
        }
    }
    *link=state->next;s.h.release(s.h.context,state);
    return rc;
}
static int pread_impl(void *v,void *token,uint64_t offset,void *destination,
                      uint32_t capacity,uint32_t *read_bytes)
{
    if(!read_bytes)return IFS_FS_INVALID;
    *read_bytes=0;
    int rc=usable(v);if(rc!=IFS_FS_OK)return rc;
    OpenState *state=find_open(token,0);
    if(!state || !(state->flags&IFS_FS_OPEN_READ) || (!destination && capacity))
        return IFS_FS_INVALID;
    Node file;uint8_t raw[I];rc=node_read(&s.h,&s.g,state->inode,&file,raw);
    if(rc!=IFS_FS_OK)return rc;
    if(offset>=file.size)return IFS_FS_OK;
    uint32_t count=capacity;
    if(count>file.size-offset)count=(uint32_t)(file.size-offset);
    rc=count?rd(&s.h,(uint64_t)file.first*B+offset,destination,count):IFS_FS_OK;
    if(rc==IFS_FS_OK&&count)rc=touch_access(file.ino,raw);
    if(rc==IFS_FS_OK)*read_bytes=count;
    return rc;
}
static int pwrite_impl(void *v,void *token,uint64_t offset,const void *source,
                       uint32_t length,uint32_t *written_bytes)
{
    if(!written_bytes)return IFS_FS_INVALID;
    *written_bytes=0;
    OpenState *state=find_open(token,0);
    if(!state || !(state->flags&IFS_FS_OPEN_WRITE))return IFS_FS_ACCESS;
    int rc=write_inode(v,state->inode,offset,source,length,0);
    if(rc==IFS_FS_OK)*written_bytes=length;
    return rc;
}
/* The wrapper holds the same gate from EOF lookup through publication;
 * two successful appends cannot choose the same initial offset. */
static int append_impl(void *v,void *token,const void *p,uint32_t n,uint64_t *offset,uint32_t *written)
{
    if(!offset||!written)return IFS_FS_INVALID;
    *offset=0;*written=0;int rc=usable(v);if(rc!=IFS_FS_OK)return rc;
    OpenState *state=find_open(token,0);if(!state||!(state->flags&IFS_FS_OPEN_WRITE))return IFS_FS_ACCESS;
    Node file;uint8_t raw[I];rc=node_read(&s.h,&s.g,state->inode,&file,raw);
    if(rc!=IFS_FS_OK)return rc;
    rc=write_inode(v,file.ino,file.size,p,n,0);
    if(rc==IFS_FS_OK){*offset=file.size;*written=n;}
    return rc;
}
static int handle_resize_impl(void *v,void *token,uint64_t length)
{
    OpenState *state=find_open(token,0);
    if(!state || !(state->flags&IFS_FS_OPEN_WRITE))return IFS_FS_ACCESS;
    return truncate_inode(v,state->inode,length);
}
static int handle_sync_impl(void *v,void *token,uint32_t flags)
{
    if(flags&~IFS_FS_SYNC_ALL)return IFS_FS_INVALID;
    OpenState *state=find_open(token,0);
    if(!state)return IFS_FS_INVALID;
    int rc=usable(v);
    return rc==IFS_FS_OK && (state->flags&IFS_FS_OPEN_WRITE)?barrier(&s.h):rc;
}
static int open_dir_impl(void *v,const char *path,void **out)
{
    int rc=usable(v);if(rc!=IFS_FS_OK)return rc;
    if(!root_path(path))return IFS_FS_NOT_FOUND;
    return open_state(ROOT,IFS_FS_OPEN_READ,1,out);
}
static int next_dir_impl(void *v,void *token,IfsFsEntryV2 *out)
{
    int rc=usable(v);if(rc!=IFS_FS_OK)return rc;
    OpenState *state=find_open(token,1);
    return state?directory_next(&state->next_entry,0,out):IFS_FS_INVALID;
}

/* All exported callbacks share the same non-reentrant operation gate.
 * The Common host is the sole authority for bounded physical I/O. */
#define WRAP_HOST(name,args,call) static int name args { \
    if(!enter())return IFS_FS_BUSY; \
    int rc=(call); \
    return leave(rc); }
#define WRAP_VOLUME(name,args,call) static int name args { \
    if(!enter())return IFS_FS_BUSY; \
    SessionRecord *record=find_session(v); \
    if(!record)return leave(IFS_FS_INVALID); \
    current=&record->value; \
    int rc=(call); \
    current=NULL; \
    return leave(rc); }
WRAP_HOST(probe,(const IfsFsHostRuntimeV2 *h,uint32_t *n),probe_impl(h,n))
static int mount(const IfsFsHostRuntimeV2 *h,void **v,IfsFsVolumeInfoV2 *o)
{
    if(!v || !ifs_fs_host_v2_valid(h))return IFS_FS_INVALID;
    if(!enter())return IFS_FS_BUSY;
    SessionRecord *record=h->allocate(h->context,sizeof *record);
    if(!record)return leave(IFS_FS_NO_MEMORY);
    zero(record,sizeof *record);current=&record->value;
    int rc=mount_impl(h,v,o);
    if(rc==IFS_FS_OK){record->next=sessions;sessions=record;}
    current=NULL;
    if(rc!=IFS_FS_OK)h->release(h->context,record);
    return leave(rc);
}
static int unmount(void *v)
{
    if(!enter())return IFS_FS_BUSY;
    SessionRecord **link=&sessions;
    while(*link && (*link)->value.token!=(uintptr_t)v)link=&(*link)->next;
    if(!*link)return leave(IFS_FS_INVALID);
    SessionRecord *record=*link;current=&record->value;
    IfsFsHostRuntimeV2 host=s.h;int rc=unmount_impl(v);
    if(rc==IFS_FS_OK){*link=record->next;current=NULL;host.release(host.context,record);}
    else current=NULL;
    return leave(rc);
}
WRAP_VOLUME(stat,(void *v,const char *p,IfsFsEntryV2 *o),stat_impl(v,p,o))
WRAP_VOLUME(list,(void *v,const char *p,uint32_t n,IfsFsEntryV2 *o),list_impl(v,p,n,o))
WRAP_VOLUME(read,(void *v,const char *p,uint64_t a,void *d,uint32_t n),read_impl(v,p,a,d,n))
WRAP_VOLUME(write,(void *v,const char *p,uint64_t a,const void *d,uint32_t n),write_impl(v,p,a,d,n,0))
WRAP_VOLUME(create,(void *v,const char *p,uint32_t t),create_impl(v,p,t))
WRAP_VOLUME(remove_file,(void *v,const char *p),remove_impl(v,p))
WRAP_VOLUME(hardlink,(void *v,const char *a,const char *b),hardlink_impl(v,a,b))
WRAP_VOLUME(metadata_get,(void *v,const char *p,IfsFsMetadataV2 *m),metadata_get_impl(v,p,m))
WRAP_VOLUME(metadata_set,(void *v,const char *p,const IfsFsMetadataV2 *m),metadata_set_impl(v,p,m))
WRAP_VOLUME(rename_file,(void *v,const char *a,const char *b),rename_impl(v,a,b))
WRAP_VOLUME(truncate_file,(void *v,const char *p,uint64_t n),truncate_impl(v,p,n))
WRAP_VOLUME(query,(void *v,IfsFsVolumeInfoV2 *o),query_impl(v,o))
WRAP_VOLUME(inode_counts,(void *v,uint64_t *t,uint64_t *a),inode_counts_impl(v,t,a))
WRAP_VOLUME(label,(void *v,char *p,uint32_t cap,uint32_t *n),text_field_get(v,34u,p,cap,n))
WRAP_VOLUME(set_label,(void *v,const char *p),text_field_set(v,34u,1u,p))
WRAP_VOLUME(get_name,(void *v,char *p,uint32_t cap,uint32_t *n),text_field_get(v,28u,p,cap,n))
WRAP_VOLUME(set_name,(void *v,const char *p),text_field_set(v,28u,3u,p))
WRAP_VOLUME(resize_volume,(void *v,uint64_t n,uint32_t f),resize_impl(v,n,f))
WRAP_VOLUME(check,(void *v,uint32_t flags,uint64_t *n),check_impl(v,flags,n))
WRAP_VOLUME(trim_volume,(void *v,uint64_t o,uint64_t n),trim_impl(v,o,n))
WRAP_HOST(format,(const IfsFsHostRuntimeV2 *h,uint32_t v,const char *p,uint32_t f),format_impl(h,v,p,f))
WRAP_HOST(format_options,(const IfsFsHostRuntimeV2 *h,const IfsFsFormatRequestV2 *r),format_options_impl(h,r))
WRAP_VOLUME(map,(void *v,const char *p,uint64_t f,IfsFsExtentV2 *o,uint32_t c,uint32_t *n),map_impl(v,p,f,o,c,n))
WRAP_VOLUME(plan,(void *v,const char *p,uint32_t policy,void **o),plan_impl(v,p,policy,o))
WRAP_VOLUME(execute,(void *v,void *p,uint64_t *n),execute_impl(v,p,n))
WRAP_VOLUME(verify,(void *v,void *p),verify_impl(v,p))
WRAP_VOLUME(recover,(void *v,uint32_t flags,uint64_t *n),recover_impl(v,flags,n))
WRAP_VOLUME(open_file,(void *v,const char *p,uint32_t f,void **o),open_impl(v,p,f,o))
WRAP_VOLUME(close_file,(void *v,void *p),close_state(p,0))
WRAP_VOLUME(pread_file,(void *v,void *p,uint64_t o,void *d,uint32_t c,uint32_t *n),
            pread_impl(v,p,o,d,c,n))
WRAP_VOLUME(pwrite_file,(void *v,void *p,uint64_t o,const void *d,uint32_t n,uint32_t *w),
            pwrite_impl(v,p,o,d,n,w))
WRAP_VOLUME(append_file,(void *v,void *p,const void *d,uint32_t n,uint64_t *o,uint32_t *w),append_impl(v,p,d,n,o,w))
WRAP_VOLUME(resize_file,(void *v,void *p,uint64_t n),handle_resize_impl(v,p,n))
WRAP_VOLUME(sync_file,(void *v,void *p,uint32_t f),handle_sync_impl(v,p,f))
WRAP_VOLUME(open_directory,(void *v,const char *p,void **o),open_dir_impl(v,p,o))
WRAP_VOLUME(next_directory,(void *v,void *p,IfsFsEntryV2 *o),next_dir_impl(v,p,o))
WRAP_VOLUME(close_directory,(void *v,void *p),close_state(p,1))
static int sync_volume_impl(void *v)
{
    int rc=usable(v);
    if(rc==IFS_FS_OK && writable(&s.h))rc=barrier(&s.h);
    return rc;
}
WRAP_VOLUME(sync_volume,(void *v),sync_volume_impl(v))
static void release_plan(void *v,void *p)
{
    if(!enter())return;
    SessionRecord *record=find_session(v);current=record?&record->value:NULL;
    if(current && getplan(v,p))drop_plan();
    current=NULL;
    (void)leave(IFS_FS_OK);
}
static const IfsFsMetadataOpsV2 metadata={
    .header={IFS_FS_GROUP_ABI_V2,sizeof(IfsFsMetadataOpsV2),IFS_FS_GROUP_METADATA,0,
        IFS_FS_META_GET_TIMES|IFS_FS_META_SET_TIMES|IFS_FS_META_GET_MODE|
        IFS_FS_META_SET_MODE|IFS_FS_META_HARDLINK},
    .get=metadata_get,.set=metadata_set,
    .hardlink=hardlink
};
static const IfsFsHandleAppendOpsV2 handles={.handles={
    .header={IFS_FS_GROUP_ABI_V2,sizeof(IfsFsHandleAppendOpsV2),IFS_FS_GROUP_HANDLES,0,
        IFS_FS_HANDLE_ALL},
    .open=open_file,.close=close_file,.pread=pread_file,.pwrite=pwrite_file,
    .resize=resize_file,.sync=sync_file,.open_dir=open_directory,
    .next_dir=next_directory,.close_dir=close_directory},
    .append_abi=IFS_FS_GROUP_ABI_V2,.append=append_file
};
#include "filesystem_identity_v2.h"

static int identify_format_v2(const IfsFsHostRuntimeV2 *h)
{
    uint8_t b[4];
    int rc = ifs_id_read(h, 0u, b, sizeof b);
    if (rc) return rc;
    return ifs_id_le32(b) == 0x1badfaceu ? IFS_FS_OK : IFS_FS_NOT_FOUND;
}

static const IfsFsIdentityCoreV2 core={
    {
        .header={IFS_FS_GROUP_ABI_V2,sizeof(IfsFsIdentityCoreV2),IFS_FS_GROUP_CORE,0,IFS_FS_CORE_ALL},
        .probe=probe,.mount=mount,.unmount=unmount,.stat=stat,.directory_entry=list,
        .read=read,.write=write,.create=create,.remove=remove_file,.rename=rename_file,.truncate=truncate_file
    },
    IFS_FS_IDENTITY_TAG_V2, identify_format_v2
};
static const IfsFsVolumeInodeOpsV2 volume={.names={
    .identity={.media={.volume={.header={IFS_FS_GROUP_ABI_V2,sizeof(IfsFsVolumeInodeOpsV2),IFS_FS_GROUP_VOLUME,0,
        IFS_FS_VOLUME_QUERY|IFS_FS_VOLUME_LABEL_GET|IFS_FS_VOLUME_LABEL_SET|
        IFS_FS_VOLUME_SYNC|IFS_FS_VOLUME_RESIZE|IFS_FS_VOLUME_CHECK|
        IFS_FS_VOLUME_REPAIR|IFS_FS_VOLUME_TRIM|IFS_FS_VOLUME_FORMAT},
    .query=query,.label=label,.set_label=set_label,.sync=sync_volume,
    .resize=resize_volume,.check=check,.repair=recover,.trim=trim_volume,.format=format}}},
    .name_abi=IFS_FS_GROUP_ABI_V2,.get_name=get_name,.set_name=set_name},
    .inode_abi=IFS_FS_GROUP_ABI_V2,.inode_counts=inode_counts};
static const IfsFsAllocationOpsV2 allocation_ops={
    .header={IFS_FS_GROUP_ABI_V2,sizeof(IfsFsAllocationOpsV2),IFS_FS_GROUP_ALLOCATION,0,IFS_FS_ALLOCATION_MAP},
    .map=allocation};
static const IfsFsDefragOpsV2 defrag={
    .header={IFS_FS_GROUP_ABI_V2,sizeof(IfsFsDefragOpsV2),IFS_FS_GROUP_DEFRAG,0,IFS_FS_DEFRAG_ALL},
    .map=map,.plan=plan,.execute=execute,.verify=verify,.recover=recover,.release_plan=release_plan};
/* Expose the native formatter's actual geometry and contiguous-file
 * semantics to every Common V2 consumer. No consumer needs BFS rules.
 * Minimum includes the superblock, inode table, root and one data block;
 * maximum follows the inclusive 32-bit on-disk end-byte field. */
static int format_profile(IfsFsFormatProfileV2 *p)
{
    if(!p || p->structure_bytes<sizeof *p)return IFS_FS_INVALID;
    *p=(IfsFsFormatProfileV2){
        .structure_bytes=sizeof *p,
        .flags=IFS_FS_FORMAT_ACCEPTS_LABEL|IFS_FS_FORMAT_REQUIRE_CHECK,
        .format_variant=1u,.probe_variant=1u,.exact_block_bytes=B,
        .layout=IFS_FS_LAYOUT_CONTIGUOUS_FILE,
        .minimum_bytes=(uint64_t)(2u+2u*ROOT_BLOCKS)*B,
        .recommended_bytes=2u*1024u*1024u,
        .maximum_bytes=NATIVE_MAX_BYTES};
    return IFS_FS_OK;
}
static int format_choice(uint32_t index,IfsFsFormatChoiceV2 *o)
{
    if(!o||o->structure_bytes<sizeof *o)return IFS_FS_INVALID;
    if(index)return IFS_FS_END;
    zero(o,sizeof *o);o->structure_bytes=sizeof *o;o->alternate_probe_variant=1;
    o->profile.structure_bytes=sizeof o->profile;
    copy(o->name,"SCO/UnixWare BFS",17u);
    return format_profile(&o->profile);
}
static const IfsFsFormatOptionsOpsV2 format_profile_ops={
    .choices={.base={.header={IFS_FS_GROUP_ABI_V2,sizeof(IfsFsFormatOptionsOpsV2),
        IFS_FS_GROUP_FORMAT_PROFILE,0,IFS_FS_FORMAT_PROFILE_DEFAULT},
        .get_default=format_profile},.get_choice=format_choice},
    .options_abi=IFS_FS_GROUP_ABI_V2,.supported_options=IFS_FS_FORMAT_OPTION_ALL,
    .format_options=format_options};
static const IfsFsGroupHeaderV2 *group(uint32_t id,uint32_t min,uint32_t max)
{
    if(min>IFS_FS_GROUP_ABI_V2 || max<IFS_FS_GROUP_ABI_V2)return NULL;
    if(id==IFS_FS_GROUP_HANDLES)return &handles.handles.header;
    if(id==IFS_FS_GROUP_CORE)return &core.base.header;
    if(id==IFS_FS_GROUP_METADATA)return &metadata.header;
    if(id==IFS_FS_GROUP_VOLUME)return &volume.names.identity.media.volume.header;
    if(id==IFS_FS_GROUP_DEFRAG)return &defrag.header;
    if(id==IFS_FS_GROUP_ALLOCATION)return &allocation_ops.header;
    if(id==IFS_FS_GROUP_FORMAT_PROFILE)return &format_profile_ops.choices.base.header;
    return NULL;
}
__attribute__((used,section(".ifsmeta")))static const char identity[]="IFS-MODULE:bfs:common2";
static const IfsPartitionModuleV2 api = {
    {
    .abi_version=IFS_FS_COMMON_ABI_V2,.structure_bytes=sizeof(IfsPartitionModuleV2),
    .format_id="bfs",.runtime_profiles = IFS_FS_PROFILE_HOSTED | IFS_FS_PROFILE_FREESTANDING | IFS_FS_PROFILE_FIRMWARE
        ,
    .group_mask=IFS_FS_GROUP_BIT(IFS_FS_GROUP_HANDLES)|IFS_FS_GROUP_BIT(IFS_FS_GROUP_METADATA)|
                IFS_FS_GROUP_BIT(IFS_FS_GROUP_CORE)|IFS_FS_GROUP_BIT(IFS_FS_GROUP_VOLUME)|
                IFS_FS_GROUP_BIT(IFS_FS_GROUP_DEFRAG)|IFS_FS_GROUP_BIT(IFS_FS_GROUP_ALLOCATION)|
                IFS_FS_GROUP_BIT(IFS_FS_GROUP_FORMAT_PROFILE),.query_group=group},
    IFS_PARTITION_PROVIDER_V2
};
__attribute__((visibility("default")))
const IfsFsModuleApiV2 *infiltrator_filesystem_api_v2(void){return &api.base;}
