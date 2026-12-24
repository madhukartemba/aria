"""Resistance of the supply lines from their real tracks, vias and pads. supply_lines.py [board]"""
import math, os, sys
import pcbnew
from collections import defaultdict
b=pcbnew.LoadBoard(sys.argv[1] if len(sys.argv)>1 else os.path.dirname(os.path.abspath(__file__))+'/../aria-s31.kicad_pcb')
RHO=1.72e-8*(1+.0039*25); T=35e-6      # copper at 45 C, 1 oz outer layers
VIA=RHO*1.6e-3/(math.pi*.3e-3*18e-6)   # 0.3 mm hole, 18 um plating (IPC minimum about 20)
def net(n):
    E=[]; P=defaultdict(list); W={}
    pads=[(f.GetReference()+'.'+p.GetNumber(),p) for f in b.GetFootprints() for p in f.Pads() if p.GetNetname()=='/'+n]
    def node(pt,lay):
        for k,p in pads:
            if p.IsOnLayer(lay) and p.GetEffectiveShape(lay).Collide(pcbnew.SHAPE_CIRCLE(pt,1000),0): return k
        return (round(pt.x/2e4),round(pt.y/2e4),lay)
    tr=[t for t in b.GetTracks() if t.GetNetname()=='/'+n]
    ends=[]
    for t in tr:
        if t.GetClass()=='PCB_VIA': a,c=node(t.GetPosition(),pcbnew.F_Cu),node(t.GetPosition(),pcbnew.B_Cu); E.append((a,c,VIA)); continue
    # a track that ends on the middle of another one: split there
    for t in tr:
        if t.GetClass()=='PCB_VIA': continue
        s,e=t.GetStart(),t.GetEnd(); L=t.GetLength()/1e9; pts=[(0,s),(1,e)]
        for u in tr:
            for q in ([u.GetPosition()] if u.GetClass()=='PCB_VIA' else [u.GetStart(),u.GetEnd()] if u.GetLayer()==t.GetLayer() else []):
                if u is t or not L: continue
                k=((q.x-s.x)*(e.x-s.x)+(q.y-s.y)*(e.y-s.y))/(t.GetLength()**2)
                if .001<k<.999 and math.hypot(s.x+k*(e.x-s.x)-q.x,s.y+k*(e.y-s.y)-q.y)<t.GetWidth()/2: pts.append((k,q))
        pts.sort(key=lambda x:x[0]); w=t.GetWidth()/1e9
        for (k1,p1),(k2,p2) in zip(pts,pts[1:]): E.append((node(p1,t.GetLayer()),node(p2,t.GetLayer()),max(1e-7,RHO*(k2-k1)*L/(w*T))))
    return E,[k for k,_ in pads],min([t.GetWidth()/1e6 for t in tr if t.GetClass()!='PCB_VIA'] or [0])
def solve(E,loads,src):
    N=sorted({x for a,c,_ in E for x in(a,c)},key=str); G={a:defaultdict(float) for a in N}
    for a,c,r in E:
        if a!=c: G[a][c]+=1/r; G[c][a]+=1/r
    seen={src}; st=[src]
    while st:
        for m in G[st.pop()]:
            if m not in seen: seen.add(m); st.append(m)
    N=[n for n in N if n in seen and n!=src]; ix={n:i for i,n in enumerate(N)}; k=len(N)
    A=[[0.0]*(k+1) for _ in range(k)]
    for n in N:
        i=ix[n]; A[i][i]=sum(G[n].values()); A[i][k]=-loads.get(n,0)
        for m,g in G[n].items():
            if m!=src: A[i][ix[m]]-=g
    for i in range(k):
        p=max(range(i,k),key=lambda r:abs(A[r][i])); A[i],A[p]=A[p],A[i]
        for r in range(i+1,k):
            f=A[r][i]/A[i][i]
            if f:
                for c in range(i,k+1): A[r][c]-=f*A[i][c]
    x=[0]*k
    for i in range(k-1,-1,-1): x[i]=(A[i][k]-sum(A[i][c]*x[c] for c in range(i+1,k)))/A[i][i]
    return {n:x[ix[n]] for n in N},seen
if __name__=='__main__':
    print('via %.2f mOhm'%(VIA*1e3))
    for n,src in(('VBUS','J1.A4'),('+5V','F1.2'),('+5VA','FB1.2'),('+5V_ADC','R20.2'),('+3V3A','U7.5'),('SW','U5.3')):
        E,pads,w=net(n); out=[]
        for p in pads:
            if p==src: continue
            v,seen=solve(E,{p:1.0},src); out.append(f"{p} {-v[p]*1e3:.0f}" if p in v else f"{p} not joined by tracks")
        print(n,'from',src,'mOhm (narrowest %.2f mm):'%w,', '.join(out))
