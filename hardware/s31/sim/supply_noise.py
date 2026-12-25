"""What bursts of current on the 5 V supply leave at the ADC's supply pin: Wi-Fi, and the addressable lights that were rejected for it.
How much of that reaches the recording is an assumption (40 or 60 dB less): the PCM1808's datasheet does not say. Measure it."""
import cmath, math
from spice import *
# supply: 5 V source with cable and plug, fuse, tracks -> +5V; bead -> +5VA; 10 ohm -> ADC. Capacitors as they are at 5 V (class 2 ceramics lose about half)
def net(rs=.30,ls='0.8u',cadc=27e-6,r20=10,rled=0,cled=0,who='led',esr=.005,cx=0,esrx=.05):
    n=f'''V5 a 0 dc 0
Rs a b {rs}
Ls b p5 {ls}
C1 p5 c1 6u
Rc1 c1 0 .005
Rb p5 b1 .15
Lb b1 p5a 0.4u
C4 p5a 0 .8u
R20 p5a adc {r20}
C2x adc c2 {cadc}
Rc2 c2 0 {esr}
Radc adc 0 580
Rw p5 0 1meg
'''
    if cx: n+=f'Cx adc cx {cx}\nRcx cx 0 {esrx}\n'
    if who=='led' and rled: n+=f'Rl p5 led {rled}\nCl led cl {cled}\nRcl cl 0 {esrx}\nI1 led 0 dc 0 ac 1\n'
    else: n+='I1 p5 0 dc 0 ac 1\n'
    return n
def tf(**k):
    f,v,w=run(net(**k),'ac dec 60 10 100k','frequency','v(adc)','v(p5)'); f=[abs(x) for x in f]; return f,[abs(x) for x in v],[abs(x) for x in w]
def look(t,x,i=1):
    f=t[0]; j=max(0,min(len(f)-2,next((k for k in range(len(f)) if f[k]>x),len(f)-1)-1)); a=(math.log(x/f[j]))/math.log(f[j+1]/f[j]); return math.exp(math.log(t[i][j])*(1-a)+math.log(t[i][j+1])*a)
def tones(t,I,D,f0=1000,i=1): # rms of each harmonic of a square current I (A) with duty D
    return [(n*f0,2*I/(n*math.pi)*abs(math.sin(n*math.pi*D))/2**.5*look(t,n*f0,i)) for n in range(1,int(20000/f0)+1)]
FS=1.5/2**.5*.96; dB=lambda v:20*math.log10(max(v,1e-15)/FS)
t=tf(); print('ohm from a current on +5V to the voltage at the ADC: '+', '.join('%g Hz %.4f'%(x,look(t,x)) for x in(50,100,1000,4000,10000)))
cases=(('3 lights white, half brightness',.108,.5),('3 lights, one or two colours, 20 %',.048,.2),('3 lights, one or two colours, 5 %',.048,.05))
var=(('as the ADC filter is now',{}),('lights behind 10 ohm + 60 uF',dict(rled=10,cled=60e-6)),('lights behind 10 ohm + 220 uF',dict(rled=10,cled=220e-6)),('ADC filter + 220 uF',dict(cx=220e-6)),('both 220 uF',dict(rled=10,cled=220e-6,cx=220e-6)))
print('ADDRESSABLE LIGHTS (rejected): 1 kHz tone at the ADC supply (uV rms), and in the recording if the ADC suppresses its supply by 40 / 60 dB; its own noise is -99 dBFS')
for vn,k in var:
    t=tf(**k)
    for cn,I,D in cases:
        h=tones(t,I,D); r=math.sqrt(sum(v*v for _,v in h)); print(f'  {vn:32s} {cn:36s} {r*1e6:8.0f} uV  {dB(r*.01):6.0f} / {dB(r*.001):.0f} dBFS')
print('WI-FI: bursts of 200 mA, 20 % of the time: at the ADC supply, and in the recording at 40 / 60 dB suppression')
for n,k in (('now',{}),('+220 uF',dict(cx=220e-6)),('22 ohm +220 uF',dict(r20=22,cx=220e-6)),('22 ohm +470 uF',dict(r20=22,cx=470e-6)),('good cable (0.15 ohm)',dict(rs=.15))):
    t=tf(who='x',**k); o=[]
    for f0 in(10,100,1000):
        h=[(f,v) for f,v in tones(t,.2,.2,f0) if f>=20]; r=math.sqrt(sum(v*v for _,v in h)); o.append(f'{f0}/s: {r*1e3:5.1f} mV {dB(r*.01):4.0f}/{dB(r*.001):4.0f} dBFS')
    print(f'  {n:24s}',' | '.join(o))
print('the same 1 kHz tone calculated over time, as a check')
for name,k in (('as now',{}),('lights behind 10 ohm + 220 uF',dict(rled=10,cled=220e-6))):
    n=net(**k).replace('V5 a 0 dc 0','V5 a 0 dc 5'); node='led' if k else 'p5'
    n=n.replace(f'I1 {node} 0 dc 0 ac 1',f'I1 {node} 0 pulse(0 0.048 0 1u 1u 200u 1m)')
    T,v=run(n,'tran 2u 60m 40m 2u','time','v(adc)')
    a=0;d=T[-1]-T[0]
    for i in range(len(T)-1): a+=(v[i]*cmath.exp(-2j*math.pi*1000*T[i])+v[i+1]*cmath.exp(-2j*math.pi*1000*T[i+1]))/2*(T[i+1]-T[i])
    m=sum((v[i]+v[i+1])/2*(T[i+1]-T[i]) for i in range(len(T)-1))/d
    print(name,': 1 kHz at the ADC, over time %.0f uV rms, by frequency %.0f uV; ADC supply %.3f V'%(abs(a)*2/d/2**.5*1e6,tones(tf(**k),.048,.2)[0][1]*1e6,m))
