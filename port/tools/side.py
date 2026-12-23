import json,sys,re
R=sys.argv[1]; sec=sys.argv[2]
n=json.load(open('xboxrecomp/game_files/lib_names.json'))
f=[x for x in json.load(open('xboxrecomp/tools/disasm/output/functions.json')) if x['section']==sec]
rf={int(x['start'],16):x for x in json.load(open(R+'/tools/disasm/output/functions.json')) if x['section']==sec}
rn={int(k,16):v for k,v in json.load(open(R+'/game_files/map_cnames.json')).items()}
print("== ref"); 
lo,hi=[int(a,16) for a in sys.argv[3:5]]
for a in sorted(rf):
    if lo<=a<hi: print("%06X %5d %3d %s"%(a,rf[a]['size'],len(rf[a]['called_by']),re.sub('_[0-9A-F]{8}$','',rn.get(a,'?'))))
