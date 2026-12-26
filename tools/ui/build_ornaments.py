# The UI's painted ornaments -> game/data/ornaments.json (committed): the Greek
# key, the panels' frame, the laurel wreath, the palmette and the heading rule.
# Edit the drawing here and run it from the repository root:
#   python -I tools/ui/build_ornaments.py
import json,math
R=lambda a,b,c,d,col="#ffffff":{"r":[a,b,c,d],"c":col}
def poly(pts,col="#ffffff"): return {"p":[round(v,3) for p in pts for v in p],"c":col}
def rows(bm):
    out=[]
    for y,l in enumerate(bm):
        x=0
        while x<len(l):
            if l[x]=='#':
                e=x
                while e<len(l) and l[e]=='#': e+=1
                out.append((x,y,e,y+1)); x=e
            else: x+=1
    return [R(*o) for o in out]
key=["#######.","#.....#.","#.###.#.","#.#...#.","#.#####.","#.......","########"]
O={}
O["meander"]={"size":[16,14],"grid":[8,7],"shapes":rows(key)}
# a frame: an outer line, an inner hairline that steps in at each corner round a small square
N=64; t=2; h=1; o=5; s=12
sh=[R(0,0,N,t),R(0,N-t,N,N),R(0,t,t,N-t),R(N-t,t,N,N-t)]
sh+=[R(s,o,N-s,o+h),R(s,N-o-h,N-s,N-o),R(o,s,o+h,N-s),R(N-o-h,s,N-o,N-s)]
for fx in(0,1):
    for fy in(0,1):
        def m(a,b,c,d):
            if fx:a,c=N-c,N-a
            if fy:b,d=N-d,N-b
            return R(a,b,c,d)
        sh+=[m(s,o,s+h,s+h),m(o,s,s+h,s+h),m(o,o,s-3,s-3)]
O["frame"]={"size":[N,N],"grid":[N,N],"shapes":sh}
# leaf from base point, direction, length, width
def leaf(x,y,a,L,W,n=7):
    dx,dy=math.cos(a),math.sin(a); l=[];r=[]
    for i in range(n+1):
        u=i/n; w=W*math.sin(math.pi*u**0.8)*0.5
        l.append((x+dx*L*u-dy*w,y+dy*L*u+dx*w)); r.append((x+dx*L*u+dy*w,y+dy*L*u-dx*w))
    return poly(l+r[::-1][1:-1])
def arc(cx,cy,r0,a0,a1,w,n=20):
    p=[(cx+(r0+w/2)*math.cos(a0+(a1-a0)*i/n),cy+(r0+w/2)*math.sin(a0+(a1-a0)*i/n)) for i in range(n+1)]
    q=[(cx+(r0-w/2)*math.cos(a0+(a1-a0)*i/n),cy+(r0-w/2)*math.sin(a0+(a1-a0)*i/n)) for i in range(n+1)]
    return poly(p+q[::-1])
# laurel wreath: two boughs from the foot, open at the top
sh=[]
for side in(1,-1):
    a0=math.pi/2; a1=a0-side*math.radians(152)
    sh.append(arc(50,50,36,a0+side*0.10,a1,1.6))
    for i in range(10):
        a=a0-side*math.radians(12+i*14.6)
        x,y=50+36*math.cos(a),50+36*math.sin(a); tang=a-side*math.pi/2
        L=15-0.35*i
        sh.append(leaf(x,y,tang-side*0.62*-1,L,5.4)); sh.append(leaf(x,y,tang+side*0.62*-1,L,5.4))
    ax=a1; sh.append(leaf(50+36*math.cos(ax),50+36*math.sin(ax),ax-side*math.pi/2,11,4.6))
O["wreath"]={"size":[96,96],"grid":[100,100],"shapes":sh}
# palmette (anthemion), the crown of a grave stele
sh=[]
for i in range(-4,5):
    a=-math.pi/2+i*math.radians(21); L=62-3.1*abs(i)**1.45
    dx,dy=math.cos(a),math.sin(a); bx,by=50,70; p=[];q=[]
    for k in range(13):
        u=k/12; w=(1.2+4.6*u**1.6) if u<0.86 else 5.0*math.sqrt(max(0,1-((u-0.86)/0.14)**2))
        d=9+(L-9)*u
        p.append((bx+dx*d-dy*w,by+dy*d+dx*w)); q.append((bx+dx*d+dy*w,by+dy*d-dx*w))
    sh.append(poly(p+q[::-1]))
sh.append({"e":[50,72,6.5,6.5],"c":"#ffffff"})
for side in(1,-1):
    pts=[]
    for k in range(41):   # a volute either side
        u=k/40; a=(-math.pi/2 if True else 0)+u*math.pi*3.1; r=11*(1-u*0.82)
        pts.append((50+side*(20+r*math.cos(a)*1.0),83+r*math.sin(a)))
    w=1.5; l=[];r_=[]
    for k in range(len(pts)):
        a=pts[max(0,k-1)];b=pts[min(len(pts)-1,k+1)]
        dx,dy=b[0]-a[0],b[1]-a[1];n=math.hypot(dx,dy) or 1
        l.append((pts[k][0]-dy/n*w,pts[k][1]+dx/n*w)); r_.append((pts[k][0]+dy/n*w,pts[k][1]-dx/n*w))
    for k in range(len(pts)-1): sh.append(poly([l[k],l[k+1],r_[k+1],r_[k]]))
    sh.append(poly([(50+side*4,74),(50+side*20,70.5),(50+side*20,73.5),(50+side*5,79)]))
O["palmette"]={"size":[96,96],"grid":[100,100],"shapes":sh}
# a lozenge between two tapering rules, under a heading
O["rule"]={"size":[240,9],"grid":[240,9],"shapes":[poly([(120,0),(124.5,4.5),(120,9),(115.5,4.5)]),
  poly([(0,4.5),(108,3.7),(108,5.3)]),poly([(240,4.5),(132,3.7),(132,5.3)]),
  {"e":[111.5,4.5,1.2,1.2],"c":"#ffffff"},{"e":[128.5,4.5,1.2,1.2],"c":"#ffffff"}]}
with open("game/data/ornaments.json","w",newline="\n") as f:
    f.write('{\n  "_note": "The UI\'s painted ornaments, asked for as icon:orn.<name> (engine/ui/ornaments.h). size: what it measures in dp (painted at twice that); grid: the units its shapes are in; shapes: as an item\'s icon. All white: a stylesheet tints one with image-color.",\n')
    ks=list(O)
    for k in ks:
        v=O[k]; f.write('  "%s": {"size": %s, "grid": %s, "shapes": [\n'%(k,v["size"],v["grid"]))
        f.write(",\n".join("    "+json.dumps(x) for x in v["shapes"])); f.write("\n  ]}"+(",\n" if k!=ks[-1] else "\n"))
    f.write("}\n")
