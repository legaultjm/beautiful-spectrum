import numpy as np,subprocess
c=20*1000**((np.arange(128)+.5)/128);t=np.arange(88200)/44100
run=lambda x,w:np.frombuffer(subprocess.run(['./bt','128','1',str(w)],input=x.astype('<f4').tobytes(),capture_output=True).stdout,'<f4').reshape(-1,128)
for w in(3,4,5,8):
    o=[]
    for f in(20,25,31.5,40):
        p=10*np.log10(run(np.sin(2*np.pi*f*t),w)[-1]+1e-12);k=p.argmax();o.append(f"{f}Hz->{c[k]:.1f}({p[k]:.1f}dB,{(p>p[k]-3).sum()}col)")
    # two tones, dip between them
    p=10*np.log10(run(np.sin(2*np.pi*41.2*t)+np.sin(2*np.pi*55*t),w)[-20:].mean(0));a,b=[np.argmin(abs(c-f)) for f in(41.2,55)]
    kick=np.zeros(44100);n=np.arange(13230)/44100;kick[7350:7350+13230]=np.sin(2*np.pi*(50*n+4*(1-np.exp(-n*30))))*np.exp(-n*9)
    q=run(kick,w);lo=q[:,c<120].max(1);pk=lo.argmax()
    print(w,'Hz',*o,'| E1+A1 dip %.1f dB'%(min(p[a],p[b])-p[a:b].min()),'| kick: within 6 dB of peak after %d ms, peak %d ms'%(1000*([i for i in range(len(lo)) if lo[i]>lo[pk]/4][0]+1-10)/60,1000*(pk+1-10)/60))
