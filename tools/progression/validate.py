import sys; sys.path.insert(0, sys.argv[1])
from data import *
def parse(s):
    out=[]
    for p in filter(None, s.split(',')):
        k,v=p.split(':'); out.append((k, None if v=='!' else int(v)))
    return out
TOOLS={"pick":{"flint_pick":1,"copper_pick":2,"bronze_pick":3,"iron_pick":4,"clockwork_drill":5,"orichalcum_drill":5,"aether_pick":6},
       "axe":{"flint_axe":1,"copper_axe":2,"bronze_axe":3,"iron_axe":4,"steel_axe":5,"aether_axe":6},
       "dig":{"digging_stick":1,"shovel":2}}
BOSS={"satyr_offering":["satyr_horns","naiads_breath"],"ferryman_toll":["ferryman_oar","styx_quench"],
      "automaton_heart":["forge_hammer","automaton_grapple"],"siege_trial":["aegis_shard","aegis_ward"],"olympus_key":["thunderbolt"]}
tier={}; kind={}
for r in RAW: tier[r[0]]=r[2]; kind[r[0]]='raw'
for d in DROPS: tier[d[0]]=d[2]; kind[d[0]]='drop'
recs=[(x[0],x[4],x[5],x[6],x[2]) for x in R]+[(f[0],f[3],f[4],f[5],f[2]) for f in FOOD]
for x in R: tier[x[0]]=x[2]; kind[x[0]]=x[3]
for f in FOOD: tier[f[0]]=f[2]; kind[f[0]]='food'
errs=[]
ids=[x[0] for x in RAW]+[x[0] for x in DROPS]+[x[0] for x in recs]
dup={i for i in ids if ids.count(i)>1}
if dup: errs.append(f"duplicate ids {dup}")
for oid,st,lvl,inp,t in recs:
    if st!='hands' and st not in tier: errs.append(f"{oid}: unknown station {st}")
    for k,n in parse(inp):
        if k not in tier: errs.append(f"{oid}: unknown input {k}")
        elif tier[k]>t: errs.append(f"{oid} (T{t}) uses {k} (T{tier[k]})")
    if st in tier and tier[st]>t: errs.append(f"{oid} (T{t}) at station {st} (T{tier[st]})")
# reachability
have=set(); stage={}
step=0
while True:
    step+=1; new=set()
    for r in RAW:
        rid,_,t,_,_,tk,mt,gate,_=r
        if rid in have: continue
        ok = tk in("hand","hunt","fish") or mt==0 or any(tool in have and lvl>=mt for tool,lvl in TOOLS[tk].items())
        if gate and gate not in have: ok=False
        if ok: new.add(rid)
    for oid,st,lvl,inp,t in recs:
        if oid in have: continue
        if (st=='hands' or st in have) and all(k in have for k,_ in parse(inp)): new.add(oid)
    for off,dr in BOSS.items():
        if off in have:
            for d in dr:
                if d not in have: new.add(d)
    if not new: break
    for n in new: stage[n]=step
    have|=new
for i in ids:
    if i not in have: errs.append(f"unreachable: {i}")
print("items:",len(set(ids)),"recipes:",len(recs),"raw:",len(RAW),"steps:",step)
print("\n".join(errs) if errs else "ALL CHECKS PASSED")

# Gate-leak check: with boss k's drops removed, which items of tier > k are still reachable?
def reach(block):
    have=set()
    while True:
        new=set()
        for r in RAW:
            rid,_,t,_,_,tk,mt,gate,_=r
            if rid in have: continue
            ok = tk in("hand","hunt","fish") or mt==0 or any(tool in have and lvl>=mt for tool,lvl in TOOLS[tk].items())
            if gate and gate not in have: ok=False
            if ok: new.add(rid)
        for oid,st,lvl,inp,t in recs:
            if oid in have: continue
            if (st=='hands' or st in have) and all(k in have for k,_ in parse(inp)): new.add(oid)
        for off,dr in BOSS.items():
            if off in have and off not in block:
                for d in dr:
                    if d not in have: new.add(d)
        if not new: return have
        have|=new
order=["satyr_offering","ferryman_toll","automaton_heart","siege_trial"]
for k,off in enumerate(order, start=1):
    h=reach({off})
    leak=sorted(i for i in h if tier.get(i,0)>k and kind.get(i)!='raw')
    leak_raw=sorted(i for i in h if tier.get(i,0)>k and kind.get(i)=='raw')
    print(f"Without boss {k}: {len(leak)} crafted items and {len(leak_raw)} raws above T{k} still reachable")
    print("   crafted:", ", ".join(leak))
    print("   raw:", ", ".join(leak_raw))

used=set()
for oid,st,lvl,inp,t in recs:
    used.add(st)
    for k,_ in parse(inp): used.add(k)
END={'tool','weapon','ammo','armour','food','building','furniture','machine','boat','consumable','offering','station','upgrade'}
unused=[i for i in ids if i not in used and kind.get(i) in ('raw','intermediate')]
print("unused raws/intermediates:", unused)
