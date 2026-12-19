/* SPDX-License-Identifier: GPL-2.0-or-later
 * Private x86-64 kernel. Each lane follows one independent candidate, so
 * the order of the field summation and Newton iterations stays scalar.
 * The gate, gain control and downstream PLL still see pulses in order.
 */
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__)) && !defined(PS_FLUX_SCALAR)
#include <immintrin.h>
#define PS_FLUX_AVX2 1
#define BLOCK 64
typedef struct {
    double x[BLOCK+12],a[BLOCK+12],h[BLOCK+12],inv[BLOCK+12];
    double peak[BLOCK],v[BLOCK],dv[BLOCK];
} PeakBlock;

/* Only the explicit residual corrections below may contract. */
#if defined(__clang__)
#define VECTOR_FN __attribute__((target("avx2,fma")))
#else
#define VECTOR_FN __attribute__((target("avx2,fma"),optimize("fp-contract=off")))
#endif
#define LOAD(p) _mm256_loadu_pd(p)
#define STORE(p,x) _mm256_storeu_pd((p),(x))
#define V(x) _mm256_set1_pd(x)

static VECTOR_FN inline __m256d bounded(__m256d v,__m256d lim)
{
    return _mm256_max_pd(_mm256_setzero_pd()-lim,_mm256_min_pd(lim,v));
}

static VECTOR_FN inline __m256d magnitude(__m256d v)
{
    return _mm256_andnot_pd(V(-0.),v);
}

static VECTOR_FN inline __m256d grain4(__m128i x)
{
    x=_mm_xor_si128(x,_mm_srli_epi32(x,16));
    x=_mm_mullo_epi32(x,_mm_set1_epi32(0x7feb352d));
    x=_mm_xor_si128(x,_mm_srli_epi32(x,15));
    x=_mm_mullo_epi32(x,_mm_set1_epi32((int)UINT32_C(0x846ca68b)));
    x=_mm_xor_si128(x,_mm_srli_epi32(x,16));
    /* All intermediate values are dyadic and exactly representable. */
    x=_mm_xor_si128(x,_mm_set1_epi32(INT32_MIN));
    return (_mm256_cvtepi32_pd(x)+V(.5))*V(1./2147483648.);
}

static VECTOR_FN inline __m256d noise4(__m256d x,__m128i seed,__m256d scale)
{
#if defined(__clang__)
#pragma clang fp contract(off)
#endif
    x=V(2.)*_mm256_max_pd(V(0.),_mm256_min_pd(V(Q16),x));
    __m128i index=_mm256_cvttpd_epi32(x);
    __m256d t=x-_mm256_cvtepi32_pd(index);
    index=_mm_add_epi32(index,seed);
    return scale*((V(1.)-t)*grain4(index)+t*grain4(_mm_add_epi32(index,_mm_set1_epi32(1))));
}

/* Four consecutive quantized transitions fit one 256-bit load. The low
 * dword is an unsigned position, the high one packs signed strength and
 * unsigned width. Outside the track, use the same zero pulse as scalar. */
static VECTOR_FN void prepare4(PeakBlock *b,const Reader *r,const ps_flux_transition *flux,
                               unsigned n,unsigned first,unsigned count)
{
#if defined(__clang__)
#pragma clang fp contract(off)
#endif
    const ps_flux_config *c=r->c;
    const unsigned span=c->fidelity?6:1;
    for(unsigned j=6-span;j<count+6+span;){
        unsigned k=first+j-6;
        if(k>=n||n-k<4||j+4>count+6+span){
            Pulse p=k<n?pulse(r,flux+k):(Pulse){0,0,1};
            b->x[j]=p.x;b->a[j]=p.amplitude;b->h[j]=p.h;
            if(c->fidelity)b->inv[j]=1/p.h;
            j++;
            continue;
        }
        __m256i data=_mm256_loadu_si256((const __m256i *)(flux+k));
        data=_mm256_permutevar8x32_epi32(data,_mm256_setr_epi32(0,2,4,6,1,3,5,7));
        __m128i pos=_mm256_castsi256_si128(data),fields=_mm256_extracti128_si256(data,1);
        __m128i mag=_mm_srai_epi32(_mm_slli_epi32(fields,16),16);
        __m256d x=(_mm256_cvtepi32_pd(_mm_xor_si128(pos,_mm_set1_epi32(INT32_MIN)))+V(2147483648.))/V(Q16);
        __m256d h=V(r->width)+_mm256_cvtepi32_pd(_mm_srli_epi32(fields,16))*V(1./8192.);
        __m256d a=V(r->strength)*_mm256_cvtepi32_pd(mag)/V(32767.);
        if(c->wear||r->age){
            __m128i hash=_mm_xor_si128(pos,_mm_set1_epi32((int)(c->seed^UINT32_C(0x59294651))));
            __m256d weak=V(.5)+V(.5)*grain4(hash);
            __m256d factor=V(1.)-V(c->wear*.47)*weak-V(r->age)*(V(.3)+V(1.6)*weak*weak);
            a*=_mm256_max_pd(V(0.),_mm256_min_pd(V(1.),factor));
        }
        if(c->defect_width>0){
            __m256d u=V(2.)*(x-V(c->defect_center))/V(c->defect_width);
            __m256d loss=V(c->defect_depth)*(V(1.)-u*u)*(V(1.)-u*u);
            a*=V(1.)-_mm256_and_pd(_mm256_cmp_pd(magnitude(u),V(1.),_CMP_LT_OQ),loss);
        }
        STORE(b->x+j,x);
        STORE(b->a+j,a*V(r->width)/h);
        STORE(b->h+j,h);
        if(c->fidelity)STORE(b->inv+j,V(1.)/h);
        j+=4;
    }
}

/* Each width h participates in many overlapping pulse windows. Reuse
 * the rounded reciprocal. A single multiply need not round as a/h.
 * The first fused residual correction produces a faithful quotient
 * (within one ulp), the second rounds to nearest as for hardware div.
 * The public scan validates all inputs and selects round-to-nearest
 * only. h is bounded between 1e-7 and 5e7. Positions are Q16, and
 * the weakest nonzero strength factors (overlap, wear and defects)
 * are differences from 1, so normal operands stay far from underflow.
 * Markstein's theorem, Harrison §4.2:
 * https://www.cl.cam.ac.uk/~jrh13/papers/sfm.pdf#page=22 */
static VECTOR_FN inline __m256d ratio4(__m256d a,__m256d h,__m256d inv)
{
    __m256d q=a*inv;
    /* Subtract q*h-a so that a zero residual preserves even q=-0. */
    q=_mm256_fnmadd_pd(_mm256_fmsub_pd(q,h,a),inv,q);
    return _mm256_fnmadd_pd(_mm256_fmsub_pd(q,h,a),inv,q);
}

static VECTOR_FN void peaks4(PeakBlock *b,const Reader *r,unsigned count)
{
#if defined(__clang__)
#pragma clang fp contract(off)
#endif
    const __m128i seed=_mm_set1_epi32((int)(r->c->seed+UINT32_C(0xac58c431)*r->c->pass));
    const __m256d scale=V(r->noise*2.12132034356);
    for(unsigned i=0;i<count;i+=4){
        const double *px=b->x+i+6,*pa=b->a+i+6,*ph=b->h+i+6;
        __m256d x=LOAD(px),amp=LOAD(pa),h=LOAD(ph),lim=V(.5)*h,v,dv;
        __m256d active=_mm256_cmp_pd(magnitude(amp),V(.01),_CMP_GE_OQ);
        if(!r->c->fidelity){
            __m256d da=(x-LOAD(px-1))/LOAD(ph-1),db=(x-LOAD(px+1))/LOAD(ph+1);
            __m256d za=V(1.)/(V(1.)+da*da),zb=V(1.)/(V(1.)+db*db);
            __m256d left=LOAD(pa-1)*za,right=LOAD(pa+1)*zb;
            v=amp+left+right;
            __m256d grad=left*da*za/LOAD(ph-1)+right*db*zb/LOAD(ph+1);
            __m256d dx=grad*h*h/_mm256_blendv_pd(V(1.),amp,active);
            x-=_mm256_and_pd(active,bounded(dx,lim));
            __m256d q=V(2.)*_mm256_max_pd(V(0.),_mm256_min_pd(V(Q16),x));
            __m128i index=_mm256_cvttpd_epi32(q);
            __m256d t=q-_mm256_cvtepi32_pd(index);
            index=_mm_add_epi32(index,seed);
            __m256d base=grain4(index);
            dv=scale*(grain4(_mm_add_epi32(index,_mm_set1_epi32(1)))-base);
            v+=scale*base+t*dv;
        }else{
            for(int it=0;it<3 && _mm256_movemask_pd(active);it++){
                __m256d slope=V(0.),curvature=V(0.);
                /* Balance the divider and FMA pipelines. The final
                 * curvature division is faster as a plain divide. */
#if defined(__GNUC__) && !defined(__clang__) && __GNUC__>=8
#pragma GCC unroll 4
#endif
                for(int j=-6;j<=6;j++){
                    __m256d width=LOAD(ph+j),inv=LOAD(b->inv+i+6+j);
                    __m256d u=ratio4(x-LOAD(px+j),width,inv);
                    __m256d z=V(1.)/(V(1.)+u*u),weight=ratio4(LOAD(pa+j)*z*z,width,inv);
                    slope+=weight*u;
                    curvature+=weight*(V(4.)*z-V(3.))/width;
                }
                active=_mm256_and_pd(active,_mm256_cmp_pd(curvature*amp,V(0.),_CMP_GT_OQ));
                __m256d dx=bounded(slope/_mm256_blendv_pd(V(1.),curvature,active),lim);
                x-=_mm256_and_pd(active,dx);
                active=_mm256_and_pd(active,_mm256_cmp_pd(magnitude(dx),V(.00025),_CMP_GE_OQ));
            }
            v=noise4(x,seed,scale);
            for(int j=-6;j<=6;j++){
                __m256d u=ratio4(x-LOAD(px+j),LOAD(ph+j),LOAD(b->inv+i+6+j));
                v+=LOAD(pa+j)/(V(1.)+u*u);
            }
            dv=noise4(x+V(.25),seed,scale)-noise4(x-V(.25),seed,scale);
        }
        STORE(b->peak+i,x);
        STORE(b->v+i,v);
        STORE(b->dv+i,dv);
    }
}
#undef LOAD
#undef STORE
#undef V
#undef VECTOR_FN
#endif
