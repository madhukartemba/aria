// What the ADC's own data line (I2S, 24 of 32 bits, 64 fs) leaves in the audio band after coupling into the input: C from the board, R and 100 pF of the divider.
// i2s_leak capacitance(fF) resistance(ohm) divider capacitor(pF)
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <complex.h>
typedef double complex Z;
static void fft(Z*a,int n){for(int i=1,j=0;i<n;i++){int b=n>>1;for(;j&b;b>>=1)j^=b;j^=b;if(i<j){Z t=a[i];a[i]=a[j];a[j]=t;}}
 for(int l=2;l<=n;l<<=1){Z w=cexp(-2*M_PI*I/l);for(int i=0;i<n;i+=l){Z u=1;for(int k=0;k<l/2;k++){Z x=a[i+k],y=a[i+k+l/2]*u;a[i+k]=x+y;a[i+k+l/2]=x-y;u*=w;}}}}
int main(int c,char**v){double Cm=atof(v[1])*1e-15,R=atof(v[2]),Cn=atof(v[3])*1e-12,fs=48000;int F=1<<14,n=F*64;
 double tau=R*(Cn+Cm),dt=1/(64*fs),dec=exp(-dt/tau),kick=3.3*Cm/(Cn+Cm);
 for(int t=0;t<5;t++){double L[]={-120,-60,-20,-1,-1},fr[]={997,997,997,997,9973}; Z*a=calloc(n,sizeof(Z)); double y=0;int last=0; srand(1); double f=round(fr[t]*F/fs)*fs/F;
  for(int rep=0;rep<2;rep++)for(int i=0;i<F;i++)for(int ch=0;ch<2;ch++){ double nz=0;for(int k=0;k<12;k++)nz+=rand()/(double)RAND_MAX-.5; double s=pow(10,L[t]/20)*sin(2*M_PI*f*i/fs)+nz*pow(10,-99/20.)*.707; if(s>.9999999)s=.9999999; if(s<-1)s=-1; int w=(int)floor(s*8388608);
    for(int bit=0;bit<32;bit++){int q=(bit>=1&&bit<=24)?(w>>(24-bit))&1:0; y=y*dec+(q-last)*kick; last=q; a[(i*2+ch)*32+bit]=y*exp(-.5*dt/tau);} }
  fft(a,n); double p=0,pk=0;int kb=0; for(int k=1;k<n;k++){double q=k*fs/F; if(q<20)continue; if(q>20000)break; double m=2*cabs(a[k])*cabs(a[k])/n/n; p+=m; if(m>pk){pk=m;kb=k;}}
  double full=1.5/sqrt(2)*.944; // 0.6*4.72 Vpp
  printf("  line-in %4.0f dBFS at %5.0f Hz: leak %.2f uVrms = %.0f dBFS, strongest tone %.0f dBFS at %.0f Hz\n",L[t],f,sqrt(p)*1e6,20*log10(sqrt(p)/full),20*log10(sqrt(pk)/full),kb*fs/F); free(a);} }
