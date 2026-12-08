import sys, json, csv, os
sys.path.insert(0, sys.argv[1]); out=sys.argv[2]
from data import *
name={}
for r in RAW: name[r[0]]=r[1]
for d in DROPS: name[d[0]]=d[1]
for x in R: name[x[0]]=x[1]
for f in FOOD: name[f[0]]=f[1]
name['hands']='Hands'
def cost(s):
    parts=[]
    for p in filter(None,s.split(',')):
        k,v=p.split(':')
        parts.append(f"{name[k]} (held)" if v=='!' else f"{name[k]} {v}")
    return ", ".join(parts) if parts else "None (dug)"
def st(s,l):
    if s=='hands': return 'Hands'
    return f"{name[s]} {l}" if l>1 else name[s]
def esc(t): return t.replace('|','/')
def table(rows, cols):
    o=["| "+" | ".join(cols)+" |","| "+" | ".join("---" for _ in cols)+" |"]
    o+=["| "+" | ".join(esc(str(c)) for c in r)+" |" for r in rows]
    return "\n".join(o)
tabs={}
gate={"naiads_breath":"Naiad's Breath","styx_quench":"Styx Quench","automaton_grapple":"Automaton Grapple","aegis_ward":"Aegis Ward"}
toolname={"axe":"Axe","pick":"Pick","dig":"Dig","hand":"Hands","hunt":"Hunt","fish":"Fish"}
tiername={0:"hands",1:"flint",2:"copper",3:"bronze",4:"iron",5:"steel / drill",6:"aether"}
rows=[]
for r in sorted(RAW,key=lambda r:(r[2],r[0])):
    rid,n,t,b,src,tk,mt,g,notes=r
    tn = tiername[mt] if not (tk=='axe' and mt==5) else 'steel'
    tn = 'drill or steel' if (tk=='pick' and mt==5) else tn
    need = toolname[tk] if (tk in('hand','hunt','fish') or mt==0) else f"{toolname[tk]}, {tn}"
    if tk in ('axe','pick') and mt==0: need='Hands'
    bshort={"T0":"Rim","T1":"Scrublands","T2":"Marshes","T3":"Badlands","T4":"Highlands","T5":"Acropolis","Sea":"Sea"}[b]
    rows.append([n,f"T{t}",bshort,src,need,gate.get(g,"") ,notes])
tabs['gathering']=table(rows,["Material","Tier","Biome","Where","Tool needed","Gift needed","Notes"])
def rec(cats, extra=None):
    rows=[]
    for x in sorted([x for x in R if x[3] in cats],key=lambda x:(x[2],x[3],x[1])):
        rid,n,t,c,s,l,inp,cnt,notes=x
        nn = n if cnt==1 else f"{n} x{cnt}"
        rows.append([nn,f"T{t}",st(s,l),cost(inp),notes])
    return table(rows,["Item","Tier","Made at","Cost","Notes"])
tabs['stations']=rec({'station','upgrade'})
tabs['processing']=rec({'intermediate'})
tabs['tools']=rec({'tool','weapon','ammo'})
tabs['armour']=rec({'armour','consumable'})
tabs['building']=rec({'building','furniture'})
tabs['machines']=rec({'machine','boat'})
tabs['offerings']=rec({'offering'})
frows=[]
for f in sorted(FOOD,key=lambda f:(f[2],f[1])):
    fid,n,t,s,l,inp,h,sta,m,notes=f
    frows.append([n,f"T{t}",st(s,l),cost(inp),h,sta,m,notes])
for x in sorted([x for x in R if x[3]=='food'],key=lambda x:(x[2],x[1])):
    frows.append([x[1],f"T{x[2]}",st(x[4],x[5]),cost(x[6]),"","","",x[8]])
frows.sort(key=lambda r:(r[1],r[0]))
tabs['food']=table(frows,["Dish","Tier","Made at","Cost","Health","Stamina","Minutes","Notes"])
tabs['drops']=table([[d[1],f"T{d[2]}",d[3],d[4]] for d in DROPS],["Drop","Tier","From","Use"])
tabs['tooltiers']=table([[t,n,w] for t,n,w in TOOL_TIERS],["Tier","Tool material","Can harvest"])
os.makedirs(out,exist_ok=True)
for k,v in tabs.items(): open(f"{out}/{k}.md","w").write(v)
# exports
items=[]
for r in RAW: items.append({"id":r[0],"name":r[1],"tier":r[2],"category":"material","biome":r[3],"source":r[4],"harvest":{"tool":r[5],"min_tier":r[6],"gift":r[7]},"notes":r[8]})
for d in DROPS: items.append({"id":d[0],"name":d[1],"tier":d[2],"category":"boss_drop","from":d[3],"notes":d[4]})
recipes=[]
def pc(s):
    c=[];req=[]
    for p in filter(None,s.split(',')):
        k,v=p.split(':')
        (req.append(k) if v=='!' else c.append({"item":k,"count":int(v)}))
    return c,req
for x in R:
    c,req=pc(x[6]); items.append({"id":x[0],"name":x[1],"tier":x[2],"category":x[3],"notes":x[8]})
    r={"id":x[0],"item":x[0],"category":x[3],"cost":c,"yield":x[7]}
    if x[4]!='hands': r["station"]=x[4]; r["station_level"]=x[5]
    if req: r["requires_held"]=req
    recipes.append(r)
for f in FOOD:
    c,req=pc(f[5]); items.append({"id":f[0],"name":f[1],"tier":f[2],"category":"food","food":{"health":f[6],"stamina":f[7],"minutes":f[8]},"notes":f[9]})
    r={"id":f[0],"item":f[0],"category":"food","cost":c,"yield":1}
    if f[3]!='hands': r["station"]=f[3]; r["station_level"]=f[4]
    recipes.append(r)
json.dump({"_note":"Draft catalogue for the Olympus redesign. Shape follows game/data items.json / recipes.json; requires_held, harvest, food and tier are NEW fields.","items":items},open(f"{out}/items.draft.json","w"),indent=1)
json.dump({"_note":"Draft. requires_held = items that must be held but are not used up (boss Gifts).","recipes":recipes},open(f"{out}/recipes.draft.json","w"),indent=1)
with open(f"{out}/catalogue.csv","w",newline='') as fh:
    w=csv.writer(fh); w.writerow(["id","name","tier","category","made_at","station_level","cost","yield","biome","harvest_tool","harvest_min_tier","gift_needed","notes"])
    for r in RAW: w.writerow([r[0],r[1],r[2],"material","","","","",r[3],r[5],r[6],r[7] or "",r[8]])
    for d in DROPS: w.writerow([d[0],d[1],d[2],"boss_drop","","","","",d[3],"","","",d[4]])
    for x in R: w.writerow([x[0],x[1],x[2],x[3],x[4],x[5],x[6],x[7],"","","","",x[8]])
    for f in FOOD: w.writerow([f[0],f[1],f[2],"food",f[3],f[4],f[5],1,"","","","",f"health {f[6]}, stamina {f[7]}, {f[8]} min. {f[9]}"])
print({k:len(v) for k,v in tabs.items()}, len(items), len(recipes))

# One markdown page for docs/olympus/catalogue.md, generated: edit data.py, not the page.
sections=[("Tool tiers","tooltiers","Every pick, axe and digging tool has a tier; every node needs a minimum tier, and a few also need a boss Gift."),
 ("Gathering","gathering","Where every raw material comes from. Biomes: Rim (T0), Scrublands (T1), Marshes (T2), Badlands (T3), Highlands (T4), Acropolis (T5)."),
 ("Stations and upgrades","stations","The number after a station is the level it must reach; an upgrade raises the station beside it by one level."),
 ("Processing","processing","Smelting, milling, pressing and cutting."),
 ("Tools, weapons and ammo","tools","Damage numbers are not set yet."),
 ("Armour, charms and potions","armour","Each three-piece set has a bonus that suits the next biome."),
 ("Food and drink","food","Starting numbers for a three-slot food system."),
 ("Building and furniture","building","A row is a piece family; sizes are parameters (ADR-009)."),
 ("Machines and boats","machines",""),
 ("Boss offerings","offerings","A Gift or trophy marked (held) must be carried but is not used up."),
 ("Boss drops","drops","")]
page=["# Olympus: items and recipes catalogue","",
"GENERATED by `tools/progression/render.py` from `tools/progression/data.py`. Edit the data, then run `python3 tools/progression/validate.py tools/progression` and `python3 tools/progression/render.py tools/progression <out>`. See ADR-015 for how this reaches `game/data`.",""]
for title,key,lead in sections:
    page+=[f"## {title}",""]+([lead,""] if lead else [])+[tabs[key],""]
open(f"{out}/catalogue.md","w").write("\n".join(page))
