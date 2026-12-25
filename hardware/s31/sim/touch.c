// What a finger on the lid adds to a touch spring: 3D electric field (finite volumes, over-relaxation) round the six springs.
// touch key=value ...   Lengths in mm, x and y as on the board, z from its top. Prints in pF: all of the spring and its pad, its part to the finger.
// Checked with a ball in a hollow ball ("touch sphere=6 room=7"): 0.484 pF, exact 0.477. finger=, disc= and hole= are widths, gap= lifts the spring off
// its pad, lidgap= leaves air under the lid.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
static double P(int c,char**v,const char*k,double d){size_t n=strlen(k); for(int i=1;i<c;i++) if(!strncmp(v[i],k,n)&&v[i][n]=='=') return atof(v[i]+n+1); return d;}
int main(int c,char**v){
 double S[6][2]={{14.5,31.8},{25.5,31.8},{36.5,31.8},{47.5,31.8},{31,21.8},{31,38.6}};
 int k=P(c,v,"spring",2)-1, test=P(c,v,"sphere",0); double fx=P(c,v,"fx",S[k][0]),fy=P(c,v,"fy",S[k][1]),fd=P(c,v,"finger",0);   // finger: width of the contact, 0 = none
 double lid=P(c,v,"lid",1.8),el=P(c,v,"eps",3),od=P(c,v,"od",5),pad=P(c,v,"pad",5.5),gap=P(c,v,"gap",0),lg=P(c,v,"lidgap",0),disc=P(c,v,"disc",0),dt=P(c,v,"thick",.5),hole=P(c,v,"hole",0),slot=P(c,v,"slot",5.4),h=P(c,v,"h",.25),R=P(c,v,"room",12),clear=P(c,v,"clear",3.5),H=6.55; int coil=P(c,v,"coil",1),bare=P(c,v,"bare",0);
 double x0=S[k][0]-R,y0=S[k][1]-R; int nx=lround(2*R/h),ny=nx; if(test){x0=y0=-R;}
 double z[400]; int nz=0; z[0]=test?-R:-6; 
 #define UP(to,st) {double a=z[nz],b=(to); int m=ceil((b-a)/(st)-1e-9); for(int q=1;q<=m;q++) z[++nz]=a+(b-a)*q/m;}
 int zs=0,ze=0;
 if(test) UP(R,h) else { UP(-1.6,.5) UP(0,.2) UP(.05,.05) if(gap>0) UP(.05+gap,gap) zs=nz; UP(H-lg-(disc>0?dt:0),h) ze=nz; if(disc>0) UP(H-lg,h) if(lg>0) UP(H,lg) UP(H+lid,h) UP(H+lid+4,.4) UP(H+lid+12,1) }
 size_t n=(size_t)nx*ny*nz; float*V=calloc(n,4),*gx=calloc(n,4),*gy=calloc(n,4),*gz=calloc(n,4),*gs=calloc(n,4),*e=malloc(n*4); unsigned char*f=calloc(n,1);   // f: 0 field, 1 ground/others, 2 pad, 3 its spring, 4 finger
 #define I(i,j,l) (((size_t)(l)*ny+(j))*nx+(i))
 for(int l=0;l<nz;l++)for(int j=0;j<ny;j++)for(int i=0;i<nx;i++){double x=x0+(i+.5)*h,y=y0+(j+.5)*h,m=(z[l]+z[l+1])/2; size_t q=I(i,j,l); e[q]=1;
  if(test){double r=sqrt(x*x+y*y+m*m); f[q]=r<2.5?2:r>test?1:0; continue;}
  double best=1e9; int b=0; for(int s=0;s<6;s++){double r=hypot(x-S[s][0],y-S[s][1]); if(r<best){best=r;b=s;}}
  if(m<0&&m>-1.6){ e[q]=4.4; if(best<1.1) f[q]=b==k?2:1; else if(best>clear) f[q]=1; }
  else if(m>0&&m<.05){ if(best<pad/2) f[q]=b==k?2:1; else if(best>clear) f[q]=1; }
  else if(m>.05&&m<H){ int w=0; if(best>slot/2&&best<slot/2+3&&m>H-2.8) e[q]=el;
    if(l>=zs&&l<ze&&!bare){int t=l-zs,T=ze-zs,per=lround(1/h),th=lround(.25/h); if(!coil||t%per<th||t<2*th||t>=T-2*th) w=best<od/2&&best>od/2-.25-1e-9;}
    if(disc>0&&l>=ze&&m<H-lg&&best<disc/2&&best>hole/2) w=1;
    if(w) f[q]=b==k?3:1; }
  else if(m>H&&m<H+lid) e[q]=el;
  else if(m>H+lid&&fd>0&&hypot(x-fx,y-fy)<fd/2) f[q]=4; }
 for(int l=0;l<nz;l++)for(int j=0;j<ny;j++)for(int i=0;i<nx;i++){size_t q=I(i,j,l); double d=z[l+1]-z[l];
  #define G(a,da,db,A) ({size_t o=a; double r=(f[q]?0:(da)/2/e[q])+(f[o]?0:(db)/2/e[o]); (f[q]&&f[o])?0:(A)/r;})
  if(i<nx-1) gx[q]=G(q+1,h,h,h*d); if(j<ny-1) gy[q]=G(q+nx,h,h,h*d); if(l<nz-1) gz[q]=G(q+(size_t)nx*ny,d,z[l+2]-z[l+1],h*h); }
 size_t X=1,Y=nx,Z=(size_t)nx*ny;
 #define SUM(U) ((i<nx-1?gx[q]*(U(q+X)):0)+(i?gx[q-X]*(U(q-X)):0)+(j<ny-1?gy[q]*(U(q+Y)):0)+(j?gy[q-Y]*(U(q-Y)):0)+(l<nz-1?gz[q]*(U(q+Z)):0)+(l?gz[q-Z]*(U(q-Z)):0))
 #define ONE(a) 1.0
 #define VAL(a) V[a]
 for(int l=0;l<nz;l++)for(int j=0;j<ny;j++)for(int i=0;i<nx;i++){size_t q=I(i,j,l); gs[q]=SUM(ONE);}
 double C[5][5]={{0}}; int two=gap>0,it=0;
 for(int ex=2;ex<=(two?3:2);ex++){
  for(size_t q=0;q<n;q++) V[q]=f[q]==ex||(!two&&f[q]==3);
  double om=P(c,v,"om",1.93); for(it=0;it<4000;it++){double mx=0; for(int l=0;l<nz;l++)for(int j=0;j<ny;j++)for(int i=0;i<nx;i++){size_t q=I(i,j,l); if(f[q]||gs[q]<=0)continue; double r=SUM(VAL)/gs[q]-V[q]; V[q]+=om*r; if(fabs(r)>mx)mx=fabs(r);} if(mx<2e-6)break;}
  for(int l=0;l<nz;l++)for(int j=0;j<ny;j++)for(int i=0;i<nx;i++){size_t q=I(i,j,l); if(f[q]) C[ex][f[q]]+=(V[q]*gs[q]-SUM(VAL))*8.854e-3;}
 }
 double own,fin; if(two){ double cs=C[3][3]; own=C[2][2]-C[2][3]*C[3][2]/cs; fin=-(C[2][4]-C[2][3]*C[3][4]/cs); } else { own=C[2][2]+C[2][3]; fin=-C[2][4]; }
 printf("%.4f %.4f %.5f %d\n",own,fin,two?0:C[2][1]+C[2][2]+C[2][3]+C[2][4],it); return 0;}
