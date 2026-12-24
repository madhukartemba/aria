"""Voltage in the ground plane while 1 A flows from the lights or the module to the USB socket: a grid of 1 mm squares. ground.py [board]"""
import os, sys
import pcbnew
b=pcbnew.LoadBoard(sys.argv[1] if len(sys.argv)>1 else os.path.dirname(os.path.abspath(__file__))+'/../aria-s31.kicad_pcb')
def pads(r): return [(p.GetPosition().x/1e6,p.GetPosition().y/1e6,p.GetNumber()) for p in b.FindFootprintByReference(r).Pads() if p.GetNetname()=='/GND']
P={r:pads(r) for r in('J1','J7','J6','U3','R22','R25','U4')}
W,H=62,64; ok=lambda i,j:0<=i<W and 0<=j<H and not(i<6.5 and 14.3<j<38.4); q=.019e-6/17.5e-6*1.0   # ohm per square of the 17.5 um plane
cell=lambda x,y:(min(W-1,int(x)),min(H-1,int(y)))
usb=cell(*P['J1'][0][:2])
def solve(src):
    V=[[0.]*H for _ in range(W)]; S={src:1.}
    for it in range(1500):
        for j in range(H):
            for i in range(W):
                if not ok(i,j) or (i,j)==usb: continue
                n=[V[a][c] for a,c in((i+1,j),(i-1,j),(i,j+1),(i,j-1)) if ok(a,c)]; V[i][j]+=1.9*((sum(n)+S.get((i,j),0)*q)/len(n)-V[i][j])
    return V
for name,s in(('lights',(14,1)),('S31 module (Wi-Fi)',cell(14,26))):
    V=solve(s); g=lambda r:V[cell(*P[r][0][:2])[0]][cell(*P[r][0][:2])[1]]
    print(name,'1 A into the ground: light %.2f mV, ADC %.3f, divider R22 %.3f R25 %.3f, line-in jack %.3f, line-out jack %.3f, DAC %.3f mV'%(V[s[0]][s[1]]*1e3,*(g(r)*1e3 for r in('U3','R22','R25','J7','J6','U4'))))
