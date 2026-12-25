// Two tracks as a pair over a plane, driven against each other: impedance between them and delay. Finite differences on the cross-section, 0.01 mm.
// pair width gap height er ground-beside(0: none, or its distance) [step]  (mm). Prints the gap, ohms between the two, ps per mm.
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
static double d=.01;
static double cap(double w,double s,double h,double er,double g){ double t=.04,W=s+2*w+4,x0=2; int nx=lround(W/d)+1,ny=lround(1.6/d)+1,n=nx*ny; double*V=calloc(n,8),*e=malloc(n*8),q=0; char*f=calloc(n,1);
 int jt=lround(h/d),jt2=lround((h+t)/d);
 for(int j=0;j<ny;j++)for(int i=0;i<nx;i++){ double x=i*d-x0,yc=(j+.5)*d; int k=j*nx+i,in=j>=jt&&j<=jt2,a=in&&x>-1e-6&&x<w+1e-6,b=in&&x>w+s-1e-6&&x<2*w+s+1e-6,G=g>0&&in&&(x<-g||x>2*w+s+g);
  f[k]=a?1:b?2:(G||!i||!j||i==nx-1||j==ny-1)?3:0; V[k]=a?1:b?-1:0; e[k]=er==1?1:yc<h?er:yc<h+t+.02?3.8:1; }
 double om=2/(1+M_PI/(2*ny)); for(int it=0;it<20000;it++){ double m=0; for(int j=1;j<ny-1;j++)for(int i=1;i<nx-1;i++){ int k=j*nx+i; if(f[k])continue; double a=e[k],b=e[k-1],c=e[k-nx],D=e[k-nx-1];
   double R=((a+c)*V[k+1]+(b+D)*V[k-1]+(a+b)*V[k+nx]+(c+D)*V[k-nx])/(2*(a+b+c+D))-V[k]; V[k]+=om*R; if(fabs(R)>m)m=fabs(R);} if(m<1e-8)break; }
 for(int j=1;j<ny-1;j++)for(int i=1;i<nx-1;i++){ int k=j*nx+i; if(f[k]!=1)continue; double a=e[k],b=e[k-1],c=e[k-nx],D=e[k-nx-1];
   q+=((a+c)*(V[k]-V[k+1])+(b+D)*(V[k]-V[k-1])+(a+b)*(V[k]-V[k+nx])+(c+D)*(V[k]-V[k-nx]))/2; } free(V);free(e);free(f); return q*8.854e-12; }
int main(int c,char**v){ if(c>6) d=atof(v[6]); double w=atof(v[1]),s=atof(v[2]),h=atof(v[3]),er=atof(v[4]),g=atof(v[5]),C=cap(w,s,h,er,g),A=cap(w,s,h,1,g); printf("%g %.2f %.3f\n",s,2/(2.998e8*sqrt(C*A)),1e9*sqrt(C/A)/2.998e8); }
