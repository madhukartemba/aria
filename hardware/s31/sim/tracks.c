// Capacitance of two 0.2 mm tracks 0.21 mm over a plane (pF/m): finite differences on the cross-section.
// tracks gap(mm) pour(0/1: ground between and beside them). Prints gap, pour, own and mutual capacitance: the lines of tracks.txt.
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
int main(int c,char**v){double s=atof(v[1]),d=.0175,h=.21,w=.2,t=.035,W=s+2*w+5; int pour=atoi(v[2]); int nx=W/d+1,ny=1.9/d+1,n=nx*ny; double x0=2.5;
 double*V=calloc(n,8),*e=malloc(n*8); char*f=calloc(n,1); 
 #define I(i,j) ((j)*nx+(i))
 int jt=lround(h/d),jt2=lround((h+t)/d);
 for(int j=0;j<ny;j++)for(int i=0;i<nx;i++){double x=i*d-x0; int in=j>=jt&&j<=jt2; int a=in&&x>-1e-6&&x<w+1e-6,b=in&&x>w+s-1e-6&&x<2*w+s+1e-6,g=0;
  if(pour&&in){ if(x<-.2||x>2*w+s+.2) g=1; if(x>w+.2-1e-6&&x<w+s-.2+1e-6) g=1; }
  int k=I(i,j); f[k]=a?1:b?2:(g||i==0||j==0||i==nx-1||j==ny-1)?3:0; V[k]=a; double yc=(j+.5)*d; e[k]=yc<h?4.4:yc<h+t+.02?3.8:1; }
 double om=2/(1+M_PI/(nx<ny*2?nx:ny*2));
 for(int it=0;it<20000;it++){double m=0; for(int j=1;j<ny-1;j++)for(int i=1;i<nx-1;i++){int k=I(i,j); if(f[k])continue; double a=e[k],b=e[k-1],cc=e[k-nx],D=e[k-nx-1];
   double R=((a+cc)*V[k+1]+(b+D)*V[k-1]+(a+b)*V[k+nx]+(cc+D)*V[k-nx])/(2*(a+b+cc+D))-V[k]; V[k]+=om*R; if(fabs(R)>m)m=fabs(R);} if(m<1e-9)break;}
 double q[4]={0}; for(int j=1;j<ny-1;j++)for(int i=1;i<nx-1;i++){int k=I(i,j); if(f[k]!=1&&f[k]!=2)continue; double a=e[k],b=e[k-1],cc=e[k-nx],D=e[k-nx-1];
   q[(int)f[k]]+=((a+cc)*(V[k]-V[k+1])+(b+D)*(V[k]-V[k-1])+(a+b)*(V[k]-V[k+nx])+(cc+D)*(V[k]-V[k-nx]))/2;}
 printf("%g %d %.4f %.3f\n",s,pour,q[1]*8.854,-q[2]*8.854);}
