"""Which library functions the game's own code (.text) calls, and which library data it touches directly."""
import json,re,capstone,collections,sys
sys.path.insert(0,'port/tools')
from lib_names import Xbe,MD
X=Xbe('xboxrecomp/game_files/default.xbe')
n={int(k,16):v for k,v in json.load(open('xboxrecomp/game_files/lib_names.json')).items()}
f=json.load(open('xboxrecomp/tools/disasm/output/functions.json'))
calls=collections.defaultdict(collections.Counter); data=collections.defaultdict(collections.Counter)
st={int(x['start'],16) for x in f}
for x in f:
    if x['section']!='.text': continue
    s,e=int(x['start'],16),int(x['end'],16)
    for i in MD.disasm(X.read(s,e-s),s):
        for op in i.operands:
            v=(op.imm if op.type==2 else op.mem.disp if op.type==3 else 0)&0xffffffff
            sec=X.sec_of(v) if v>0x11000 else None
            if not sec or sec[0] not in('D3D','DSOUND','XMV','XPP','D3DX','XGRPH','WMADEC'): continue
            if op.type==2 and (i.mnemonic in('call',) or i.mnemonic[0]=='j'): calls[sec[0]][v]+=1
            else: data[sec[0]][(v, v in st)]+=1
for s in calls:
    print('==',s); 
    for v,c in sorted(calls[s].items()): print("  %06X x%d %s"%(v,c,n.get(v,'?')))
for s in data:
    print('== data/ptr',s); 
    for (v,fn),c in sorted(data[s].items()): print("  %06X x%d %s"%(v,c,n.get(v,'FUNC?') if fn else ''))
