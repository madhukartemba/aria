// For gerber.py: which copper hangs together, and how far apart the rest is. Pictures are w x h, one byte per pixel.
#include <stdlib.h>
#include <math.h>
static int *up;
static int root(int a){ while(up[a]!=a) a=up[a]=up[up[a]]; return a; }
static void join(int a,int b){ a=root(a); b=root(b); if(a<b) up[b]=a; else up[a]=b; }
// copper: n layers one after the other. holes: x, y, radius in pixels of the m plated ones. label: number of the net-like island of every pixel, 0 without copper
void islands(const unsigned char*copper,int n,int w,int h,const double*holes,int m,int*label){
  long s=(long)w*h; up=malloc((n*s+1)*sizeof(int)); for(long i=0;i<=n*s;i++) up[i]=i;
  for(int l=0;l<n;l++) for(int y=0;y<h;y++) for(int x=0;x<w;x++){ long i=l*s+(long)y*w+x; if(!copper[i]) continue;
    if(x&&copper[i-1]) join(i+1,i); if(y&&copper[i-w]) join(i+1,i-w+1); }
  for(int k=0;k<m;k++){ int first=0; double X=holes[3*k],Y=holes[3*k+1],r=holes[3*k+2]+1.5;      // the plating joins all layers that touch it
    for(int l=0;l<n;l++) for(int a=0;a<360;a+=3){ int x=lround(X+r*cos(a*M_PI/180)),y=lround(Y+r*sin(a*M_PI/180)); if(x<0||y<0||x>=w||y>=h) continue;
      long i=l*s+(long)y*w+x; if(copper[i]){ if(first) join(first,i+1); else first=i+1; } } }
  for(long i=0;i<n*s;i++) label[i]=copper[i]?root(i+1):0; free(up); }
// smallest distance (pixels, up to r) between pixels of a and pixels of b that carry another label; where: x, y of a
double apart(const int*a,const int*b,int w,int h,int r,int*where){ double best=1e9;
  for(int y=0;y<h;y++) for(int x=0;x<w;x++){ int v=a[y*w+x]; if(!v) continue;
    if(x&&y&&x<w-1&&y<h-1&&a[y*w+x-1]==v&&a[y*w+x+1]==v&&a[(y-1)*w+x]==v&&a[(y+1)*w+x]==v) continue;                  // only the edge of an island
    for(int j=-r;j<=r;j++) for(int i=-r;i<=r;i++){ int X=x+i,Y=y+j; if(X<0||Y<0||X>=w||Y>=h) continue; int u=b[Y*w+X]; if(!u||u==v) continue;
      double d=hypot(i,j)-1; if(d<best){ best=d; where[0]=x; where[1]=y; } } }
  return best; }
