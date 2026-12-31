import numpy as np,subprocess,sys,json
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
SR=44100
def load(p,s):
    return np.frombuffer(subprocess.run(["ffmpeg","-v","error","-i",p,"-map",f"0:{s}","-f","f32le","-"],capture_output=True).stdout,"<f4").reshape(-1,2)
def bank(x,w):
    m=x.shape[1]*2
    p=np.frombuffer(subprocess.run(["./bt","128",str(m),str(w)],input=x.reshape(len(x),-1).astype('<f4').tobytes(),capture_output=True).stdout,'<f4').reshape(-1,m//2,2,128)
    return p.sum(2)
def one(p):
    mix=load(p,0);T=np.stack([load(p,s) for s in(1,2,4,3)],1)
    out=np.frombuffer(subprocess.run(["./sep","/tmp/dl/bal/x/network.dat","/tmp/dl/bal/x/head.dat"],input=mix.tobytes(),capture_output=True).stdout,'<f4').reshape(-1,4,2)
    n=min(len(out)-127,len(T))
    if "Angels" in p.name or "AM Contra" in p.name:
        np.concatenate([mix[None,:n].transpose(1,0,2),out[127:127+n]],1).reshape(n,-1).tofile("demo_"+p.name[:3].strip()+".f32")
    return p.name,bank(T[:n],5),bank(out[127:127+n],5)
with ThreadPoolExecutor(4) as ex: S=list(ex.map(one,sorted(Path("/tmp/dl/mus/x/test").glob("*.mp4"))))
for tau in(0,.03,.05,.08,.15):
    ok=tot=0;err=[];lowok=lowtot=0
    for _,T,E in S:
        t=T.sum(1);lit=t>t.max()*10**-4.5;lit[:60]=0
        st=T/(t[:,None]+1e-20);se=E/(E.sum(1)[:,None]+1e-20)
        if tau:
            a=1-np.exp(-1/60/tau);z=se[0].copy();q=[]
            for f in se:z=z+a*(f-z);q.append(z)
            se=np.array(q)
        c=lit&(st.max(1)>.6);r=(st.argmax(1)==se.argmax(1))
        ok+=r[c].sum();tot+=c.sum();lowok+=r[:,:46][c[:,:46]].sum();lowtot+=c[:,:46].sum()
        # height error per stem in dB-scale 0..1 over 45 dB
        hh=lambda s:np.clip((10*np.log10(s*t[:,None]/t.max()+1e-12)+45)/45,0,1)
        err.append(abs(hh(st)-hh(se))[60:].mean())
    print('smoothing',tau,'right stem %.3f'%(ok/tot),'below 240 Hz %.3f'%(lowok/lowtot),'mean height error %.3f of full height'%np.mean(err))
