"""Runs circuits in ngspice, with the library that comes with KiCad. Another one: NGSPICE=/path/to/libngspice.so"""
import ctypes as C, math, os
L=C.CDLL(os.environ.get('NGSPICE','/Applications/KiCad/KiCad.app/Contents/PlugIns/sim/libngspice.0.dylib'))
log=[]
CB1=C.CFUNCTYPE(C.c_int,C.c_char_p,C.c_int,C.c_void_p); CB3=C.CFUNCTYPE(C.c_int,C.c_int,C.c_bool,C.c_bool,C.c_int,C.c_void_p); CB4=C.CFUNCTYPE(C.c_int,C.c_void_p,C.c_int,C.c_int,C.c_void_p); CB5=C.CFUNCTYPE(C.c_int,C.c_void_p,C.c_int,C.c_void_p); CB6=C.CFUNCTYPE(C.c_int,C.c_bool,C.c_int,C.c_void_p)
keep=[CB1(lambda s,i,u:log.append(s.decode(errors='replace')) or 0),CB1(lambda s,i,u:0),CB3(lambda *a:0),CB4(lambda *a:0),CB5(lambda *a:0),CB6(lambda *a:0)]
L.ngSpice_Init(*keep,None)
class cplx(C.Structure): _fields_=[('r',C.c_double),('i',C.c_double)]
class vec(C.Structure): _fields_=[('name',C.c_char_p),('type',C.c_int),('flags',C.c_short),('real',C.POINTER(C.c_double)),('comp',C.POINTER(cplx)),('n',C.c_int)]
L.ngGet_Vec_Info.restype=C.POINTER(vec); L.ngGet_Vec_Info.argtypes=[C.c_char_p]
def run(net,cmd,*names):
    """net: the circuit, cmd: the analysis, names: vectors to return. Names in lower case."""
    lines=['* x']+[l.strip() for l in net.strip().splitlines()]+['.end']; A=(C.c_char_p*(len(lines)+1))(*[l.encode() for l in lines],None)
    del log[:]; assert L.ngSpice_Circ(A)==0,log[-5:]
    L.ngSpice_Command(cmd.encode()); R=[]
    for n in names:
        v=L.ngGet_Vec_Info(n.encode()); assert v,(n,log[-8:]); v=v.contents
        R.append([complex(v.comp[i].r,v.comp[i].i) for i in range(v.n)] if v.comp else [v.real[i] for i in range(v.n)])
    return R
db=lambda x:20*math.log10(max(abs(x),1e-30))
def at(f,y,x):
    i=min(range(len(f)),key=lambda i:abs(math.log(abs(f[i])/x))); return y[i]
