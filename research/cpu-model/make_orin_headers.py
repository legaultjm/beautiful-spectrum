#!/usr/bin/env python3
"""Write Orin versions of two StemgenRT headers: make_orin_headers.py STEMGENRT_DIR OUT_DIR

Checks the exact upstream files, then swaps the portable loops for neon_kernels.h.
StemgenRT code is MIT licensed; the generated files keep that license.
"""
import hashlib
import sys
from pathlib import Path

SHA = {"fused_specialists.h": "cd635b35342150bf951b13b6c61f78150243c5421f15e5c4d120cefa3b262cc6",
       "fused_chain.h": "94719765e98f27569d562826ef9de0a8b71e66ff08e520c04e93757fb3e90a5c"}
EDITS = [
    ("namespace stemgenrt::fused {\n", '#include "neon_kernels.h"\nnamespace stemgenrt::fused {\n'),
    ('check(bits==32,"Packed mode requires AVX2, F16C and FMA");',
     'check(bits==32||bits==16,"Expected 32 or 16 bit matrix storage");'),
    ("    static constexpr int tile_size=32;\n", "    orin::Matrix mat;\n"),
    ("""        (void)shared;
        // Keep independent accumulators adjacent so a compiler can vectorize
        // across outputs without reassociating each floating point dot product.
        const int padded=(n+tile_size-1)/tile_size*tile_size;
        full.assign(padded*k,0.f);
        for(int j=0;j<n;++j){
            const int base=j/tile_size*tile_size*k+j%tile_size;
            for(int i=0;i<k;++i)full[base+i*tile_size]=row[j*k+i];
        }
        r.resident+=full.size()*sizeof(float);
""", """        // Small matrices reused for every band stay in cache, so keep them FP32.
        mat.set(row,bias,k,n,r.bits==16 && !shared);
        r.resident+=mat.bytes();
"""),
    ("""        for(int row=0;row<rows;++row){
            for(int col=0;col<n;col+=tile_size){
                alignas(64) float sum[tile_size]{};
                const auto* w=full.data()+col*k;
                for(int i=0;i<k;++i,w+=tile_size){
                    const float v=x[row*k+i];
                    for(int j=0;j<tile_size;++j)sum[j]+=w[j]*v;
                }
                for(int j=0;j<std::min(tile_size,n-col);++j)
                    out[row*n+col+j]=sum[j]+bias[col+j];
            }
        }
""", "        mat.run(x,out,rows);\n"),
    ("    for(int i=0;i<n;++i)data[i]*=logistic(data[i]);\n", "    orin::silu(data,n);\n"),
    ("""            for(int i=0;i<width;++i){
                const float r=logistic(a[i]+b[i]);
                const float z=logistic(a[width+i]+b[width+i]);
                const float v=std::tanh(a[2*width+i]+r*b[2*width+i]);
                const int j=row*width+i;
                result[j]=v+z*(old[j]-v);
            }
""", "            orin::gru(a,b,old+row*width,result+row*width,width);\n"),
    ("            features[3*j+2]=amplitude(pair,scale);\n        }\n",
     "        }\n        for(int j=orin::amplitudes(spectrum.data(),scale,features.data()+2,2*513,3);j<2*513;++j)\n"
     "            features[3*j+2]=amplitude(spectrum.data()+j*2,scale);\n"),
    ("            for(int j=0;j<2*2049;++j)level[j]=amplitude(long_freq.data()+j*2,norm0);\n",
     "            for(int j=orin::amplitudes(long_freq.data(),norm0,level.data(),2*2049,1);j<2*2049;++j)\n"
     "                level[j]=amplitude(long_freq.data()+j*2,norm0);\n"),
    ("            for(int i=0;i<256;++i)basis[i]=std::tanh(basis[i])*logistic(gates[i]);\n",
     "            orin::gated_tanh(basis.data(),gates.data(),256);\n"),
]


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    source, out = Path(sys.argv[1]) / "stemgenrt", Path(sys.argv[2])
    text = {}
    for name, digest in SHA.items():
        raw = (source / name).read_bytes()
        if hashlib.sha256(raw).hexdigest() != digest:
            sys.exit(f"{name} is not the version this was written for")
        text[name] = raw.decode()
    s = text["fused_specialists.h"]
    for old, new in EDITS:
        if s.count(old) != 1:
            sys.exit(f"Expected exactly one match for: {old[:60]!r}")
        s = s.replace(old, new)
    text["fused_specialists.h"] = s
    out.mkdir(parents=True, exist_ok=True)
    for name, body in text.items():
        (out / name).write_text(body)
    print("Wrote", *(out / name for name in text))


if __name__ == "__main__":
    main()
