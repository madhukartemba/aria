"""Line-in and line-out: frequency response, level, noise of the resistors, and whether 2 Vrms fit."""
from spice import *
import itertools
IN='''V1 s 0 dc 0 ac 1 {src}
Rs s in {rs}
Cc in 0 {cc}
R24 in 0 {r24}
R23 in div {r23}
R22 div 0 {r22}
C29 div 0 100p
C28 div vin {c28}
Radc vin ref {zin}
Vref ref 0 {vref}'''
def lin(**k):
    d=dict(src='',rs=100,cc='300p',r24='10k',r23='10k',r22='10k',c28='10u',zin='60k',vref=2.5); d.update(k); return IN.format(**d)
f,v=run(lin(),'ac dec 50 0.1 100meg','frequency','v(vin)'); f=[abs(x) for x in f]
print('LINE-IN  gain at 1 kHz %.4f (%.2f dB)'%(abs(at(f,v,1e3)),db(at(f,v,1e3))))
r=db(at(f,v,1e3)); print('  relative to 1 kHz:',', '.join('%g Hz %.3f dB'%(x,db(at(f,v,x))-r) for x in(10,20,100,10e3,20e3,40e3,300e3,3.072e6,100e6)))
f2,v2=run(lin(c28='4u'),'ac dec 50 0.1 100k','frequency','v(vin)'); f2=[abs(x) for x in f2]; print('  coupling capacitor down to 4 uF: 20 Hz %.3f dB'%(db(at(f2,v2,20))-db(at(f2,v2,1e3))))
g=[]
for a,c,z in itertools.product((.99,1.01),(.99,1.01),('48k','60k','72k')):
    ff,vv=run(lin(r23=1e4*a,r22=1e4*c,zin=z),'ac lin 1 1000 1000','frequency','v(vin)'); g.append(abs(vv[0]))
print('  gain with 1 %% resistors and ADC input 48..72 k: %.4f .. %.4f'%(min(g),max(g)))
for name,gg in(('typical',abs(at(f,v,1e3))),('worst',max(g))):
    print('  2 Vrms source, %s: %.3f Vpp at the ADC; clips when its supply is below %.2f V'%(name,2*2*2**.5*gg,2*2*2**.5*gg/.6))
no,=run(lin(),'noise v(vin) v1 dec 50 20 20k','onoise_total'); print('  noise of the resistors: %.2f uVrms; ADC itself (99 dB, 3 Vpp) %.1f uVrms'%(no[-1]*1e6,1.0607/10**(99/20)*1e6))

OUT='''V1 dac 0 dc 0 ac 1 {src}
R17 dac out 470
C18 out 0 2n2
Cc out 0 {cc}
RL out 0 {rl}'''
print('LINE-OUT')
for rl,cc,w in(('47k','200p','amplifier 47 k, 2 m cable'),('10k','500p','amplifier 10 k, 5 m cable'),('32','200p','headphones 32 ohm')):
    f,v=run(OUT.format(src='',cc=cc,rl=rl),'ac dec 50 1 10meg','frequency','v(out)'); f=[abs(x) for x in f]; r=db(at(f,v,1e3))
    print('  %s: level %.2f dB (%.2f Vrms), 20 kHz %.3f dB, 3 MHz %.0f dB'%(w,r,2.1*10**(r/20),db(at(f,v,2e4))-r,db(at(f,v,3.072e6))-r))
no,=run(OUT.format(src='',cc='500p',rl='10k'),'noise v(out) v1 dec 50 20 20k','onoise_total'); print('  noise of the resistors: %.2f uVrms; DAC itself (112 dB) %.1f uVrms'%(no[-1]*1e6,2.1/10**(112/20)*1e6))

def gain(r22,a=1,c=1,z='60k'): f,v=run(lin(r22=r22*c,r23=1e4*a,zin=z),'ac lin 1 1000 1000','frequency','v(vin)'); return abs(v[0])
# volts at the ADC: port - total current x (cable + plug + fuse + tracks) - filter 10 ohm x ADC current - bead and its track
cases=dict(typical=(5.0,.3,.20,.02,.06,.030,.0086),bad=(4.75,.6,.25,.02,.10,.030,.011))
print('HEADROOM of the line-in')
for r22 in(10e3,):
    g=gain(r22); w=max(gain(r22,a,c,z) for a in(.99,1.01) for c in(.99,1.01) for z in('48k','60k','72k'))
    print('R22/R25 = %.0f k: needs %.2f V typical, %.2f V worst; signal %.2f dB'%(r22/1e3,4*2**.5*g/.6,4*2**.5*w/.6,db(g)))
    for n,(vp,i,*r,ia) in cases.items():
        v=vp-i*sum(r)-ia*10.15-.05*.35; m=20*math.log10(.6*v/(4*2**.5*(g if n=='typical' else w))); print('   %s: %.2f V at the ADC, headroom for 2 Vrms %+.2f dB'%(n,v,m))
