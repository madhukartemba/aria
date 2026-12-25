"""Capacitance between each quiet line and its neighbours, from the real board, and what it lets through.
Tracks and pads of the same layer; two solid planes separate the layers. crosstalk.py [board]"""
import math, os, sys
import pcbnew
from collections import defaultdict
HERE=os.path.dirname(os.path.abspath(__file__))+'/'
b=pcbnew.LoadBoard(sys.argv[1] if len(sys.argv)>1 else HERE+'../aria-s31.kicad_pcb')
T={0:[],1:[]}
for l in open(HERE+'tracks.txt'): s,p,c,m=l.split(); T[int(p)].append((float(s),float(m)))
def cm(gap,pour):                                  # pF per m, from tracks.c: gap in mm, ground between the tracks or not
    t=T[pour]; gap=max(gap,.13)
    if gap>=t[-1][0]: return 0
    if gap<=t[0][0]: return t[0][1]*t[0][0]/gap
    for (a,x),(c,y) in zip(t,t[1:]):
        if a<=gap<=c: k=(gap-a)/(c-a); return math.exp(math.log(x)*(1-k)+math.log(y)*k)
LAY=(pcbnew.F_Cu,pcbnew.B_Cu); fill={l:[z.GetFilledPolysList(l) for z in b.Zones() if not z.GetIsRuleArea() and z.GetFirstLayer()==l and z.GetNetname()=='/GND'] for l in LAY}
items={l:[] for l in LAY}
for t in b.GetTracks():
    if t.GetClass()=='PCB_VIA':
        for l in LAY: p=t.GetPosition(); items[l].append((t.GetNetname()[1:],p.x/1e6,p.y/1e6,p.x/1e6,p.y/1e6,.3))
    elif t.GetLayer() in LAY: s,e=t.GetStart(),t.GetEnd(); items[t.GetLayer()].append((t.GetNetname()[1:],s.x/1e6,s.y/1e6,e.x/1e6,e.y/1e6,t.GetWidth()/2e6))
for f in b.GetFootprints():
    for p in f.Pads():
        for l in LAY:
            if p.IsOnLayer(l) and p.GetNetname():
                q=p.GetBoundingBox(); w,h=q.GetWidth()/1e6,q.GetHeight()/1e6; x,y=q.GetCenter().x/1e6,q.GetCenter().y/1e6; r=min(w,h)/2
                items[l].append((p.GetNetname()[1:],x-(w/2-r),y-(h/2-r),x+(w/2-r),y+(h/2-r),r))
def seg(px,py,i):
    _,a,c,d,e,r=i; dx,dy=d-a,e-c; u=max(0,min(1,((px-a)*dx+(py-c)*dy)/((dx*dx+dy*dy) or 1))); qx,qy=a+u*dx,c+u*dy; return math.hypot(px-qx,py-qy)-r,qx,qy
def matrix(quiet,skip=()):
    M=defaultdict(float); step=.1
    for l in LAY:
        for v in items[l]:
            if v[0] not in quiet: continue
            n=v[0]; Ln=math.hypot(v[3]-v[1],v[4]-v[2]); K=max(1,round(Ln/step)); ds=max(Ln,2*v[5] if Ln<.01 else Ln)/K
            box=(min(v[1],v[3])-3.5,min(v[2],v[4])-3.5,max(v[1],v[3])+3.5,max(v[2],v[4])+3.5)
            near=[i for i in items[l] if i[0]!=n and i[0]!='GND' and i[0] not in skip and max(i[1],i[3])>box[0] and min(i[1],i[3])<box[2] and max(i[2],i[4])>box[1] and min(i[2],i[4])<box[3]]
            for k in range(K):
                x,y=v[1]+(k+.5)/K*(v[3]-v[1]),v[2]+(k+.5)/K*(v[4]-v[2]); best={}
                for i in near:
                    d,qx,qy=seg(x,y,i); g=d-v[5]
                    if g<3 and (i[0] not in best or g<best[i[0]][0]): best[i[0]]=(g,qx,qy)
                for a,(g,qx,qy) in best.items():
                    mid=pcbnew.VECTOR2I(int((x+qx)*5e5),int((y+qy)*5e5)); M[n,a]+=cm(g,int(any(z.Contains(mid) for z in fill[l])))*ds*1e-3     # pF
    return M
# resistance (ohm) and full scale (Vrms) of the quiet lines
R=dict(IN=100,DIV=5e3,VIN=5e3,OUT=470,DAC=20); FS=dict(IN=2.0,DIV=1.0,VIN=1.0,OUT=2.1,DAC=2.1)
M=matrix({f'{n}_{s}' for n in R for s in'LR'})
fast={'BCK','LRCK','DAC_DIN','MCLK','ADC_OUT','ADC_DOUT','BCK_MCU','LRCK_MCU','DIN_MCU','MCLK_MCU','MIC_CLK','MIC_CLK_MCU','MIC_DATA','SW','JTAG_P','JTAG_N','OPTICAL','OPTICAL_K','KNOB_PUSH','KNOB_A','KNOB_B','SCL','SDA'}
fast|={a for _,a in M if 'LIGHT' in a or a.startswith('INDICATOR') or a in('TX','RX','CC1','CC2')}
print('upper limit: as if the whole 3.3 V swing were a 20 kHz tone')
for (n,a),c in sorted(M.items(),key=lambda x:-x[1]*R[x[0][0].split('_')[0]]):
    k=n.split('_')[0]; other=a[:-1]==n[:-1] or a.split('_')[0] in R
    if a in fast or other:
        v=2*math.pi*2e4*c*1e-12*R[k]*(1.65/2**.5 if a in fast else FS[k]); d=20*math.log10(v/FS[k])
        if d>-130: print(f'  {a} into {n}: {c*1e3:.1f} fF, {d:.0f} dB'+(' (left-right)' if other else ''))
L=defaultdict(float)
for t in b.GetTracks():
    if t.GetClass()!='PCB_VIA' and t.GetLayer()==pcbnew.B_Cu: L[t.GetNetname()[1:]]+=t.GetLength()/1e6
print('on the bottom, next to the 3.3 V layer: 10 mV of ripple there reaches')
for n in sorted({f'{k}_{s}' for k in R for s in 'LR'}):
    if L[n]>.05:
        k=n.split('_')[0]; c=100e-12*L[n]*1e-3
        print(f'  {n}: {L[n]:.1f} mm, {c*1e12:.2f} pF:',', '.join('%g Hz %.0f dBFS'%(f,20*math.log10(2*math.pi*f*c*R[k]*.01/FS[k])) for f in(1e3,1e4,2e4)))
print('for i2s_leak: %.1f fF'%(1e3*max(c for (n,a),c in M.items() if n[:4]=='DIV_' and a=='ADC_OUT')))

# the capacitances themselves
A=[f'{n}_{s}' for n in('IN','DIV','VIN','OUT','DAC') for s in'LR']+['VREF']
M=matrix(set(A))
for q in A: print(q,'fF:',', '.join(f'{a} {c*1e3:.1f}' for (n,a),c in sorted(M.items(),key=lambda x:-x[1]) if n==q and c*1e3>.3)[:420])
t={f'TOUCH{i}{s}' for i in range(1,7) for s in('','_MCU')}; MT=matrix(t)
print('TOUCH'); 
G=defaultdict(float)
for (n,a),c in MT.items():
    x=n[:6]; y=a[:6] if a.startswith('TOUCH') else a
    if x!=y: G[x,y]+=c
for i in range(1,7): print(f'TOUCH{i} fF:',', '.join(f'{a} {c*1e3:.0f}' for (n,a),c in sorted(G.items(),key=lambda x:-x[1]) if n==f'TOUCH{i}')[:330])
Ln=defaultdict(float)
for k in b.GetTracks():
    if k.GetNetname().startswith('/TOUCH') and k.GetClass()!='PCB_VIA': Ln[k.GetNetname()[1:7]]+=k.GetLength()/1e6
print({k:round(v) for k,v in sorted(Ln.items())})
