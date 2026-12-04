#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
# Sums coin paid to the asset-fee burn addresses, by address and by calendar year (block time).
# Reads blk*.dat read-only. Duplicates of the same
# transaction (stale blocks) are counted once, by txid.
# usage: scan_burns.py BLOCKS_DIR MAGIC KAWPOW_TIME ADDR=label ...
import sys,glob,mmap,struct,collections,time,hashlib,json
def varint(m,o):
    b=m[o]
    if b<0xfd: return b,o+1
    if b==0xfd: return struct.unpack_from('<H',m,o+1)[0],o+3
    if b==0xfe: return struct.unpack_from('<I',m,o+1)[0],o+5
    return struct.unpack_from('<Q',m,o+1)[0],o+9
A58='123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz'
def h160(a):
    n=0
    for c in a: n=n*58+A58.index(c)
    return n.to_bytes(25,'big')[1:21]
watch={}
seen=set()
tot=collections.defaultdict(int); cnt=collections.defaultdict(int)
year=collections.defaultdict(int); yc=collections.defaultdict(int); month=collections.defaultdict(int)
def tx(m,o,btime):
    st=o; o+=4; seg=m[o]==0 and m[o+1]==1
    if seg: o+=2
    n,o=varint(m,o); nin=n
    for _ in range(n):
        l,o=varint(m,o+36); o+=l+4
    n,o=varint(m,o); hits=[]
    for _ in range(n):
        v=struct.unpack_from('<Q',m,o)[0]
        l,o=varint(m,o+8)
        if l>=25 and m[o]==0x76 and m[o+1]==0xa9:
            k=bytes(m[o+3:o+23])
            if k in watch: hits.append((watch[k],v))
        o+=l
    wend=o
    if seg:
        for _ in range(nin):
            k,o=varint(m,o)
            for _ in range(k):
                l,o=varint(m,o); o+=l
    end=o+4
    if hits:
        if seg: raw=bytes(m[st:st+4])+bytes(m[st+6:wend])+bytes(m[o:end])
        else: raw=bytes(m[st:end])
        txid=hashlib.sha256(hashlib.sha256(raw).digest()).digest()
        if txid not in seen:
            seen.add(txid)
            y=time.gmtime(btime)
            for a,v in hits:
                tot[a]+=v; cnt[a]+=1; year[(y.tm_year,a)]+=v; yc[(y.tm_year,a)]+=1
                month['%04d-%02d'%(y.tm_year,y.tm_mon)]+=v
    return end
def main():
    d,magic,start=sys.argv[1],bytes.fromhex(sys.argv[2]),int(sys.argv[3])
    for arg in sys.argv[4:]:
        a,l=arg.split('='); watch[h160(a)]=l
    nb=0; t0=time.time(); tmin=1<<40; tmax=0
    for f in sorted(glob.glob(d+'/blk*.dat')):
        with open(f,'rb') as fh:
            m=mmap.mmap(fh.fileno(),0,access=mmap.ACCESS_READ); o=0
            while o+8<=len(m):
                if m[o:o+4]!=magic: break
                size=struct.unpack_from('<I',m,o+4)[0]; h=o+8
                if h+size>len(m): break
                bt=struct.unpack_from('<I',m,h+68)[0]; tmin=min(tmin,bt); tmax=max(tmax,bt)
                n,p=varint(m,h+(120 if bt>=start else 80))
                for _ in range(n): p=tx(m,p,bt)
                nb+=1; o=h+size
            m.close()
    out={'blocks_read':nb,'first_time':tmin,'last_time':tmax,'seconds':round(time.time()-t0),
         'total':{a:[tot[a]/1e8,cnt[a]] for a in sorted(tot)},
         'by_year':{str(y):{a:[year[(y,a)]/1e8,yc[(y,a)]] for (yy,a) in year if yy==y} for y in sorted({k[0] for k in year})},
         'by_month':{k:month[k]/1e8 for k in sorted(month)}}
    print(json.dumps(out,indent=1))
if __name__=='__main__': main()
