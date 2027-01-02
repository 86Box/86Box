"""Compile the actual 808x multiply helper and 69h/6Bh handlers against math.

This isolates arithmetic, register selection and CF/OF. It does not model bus
transactions or establish hardware cycle timings. GCC or Clang is required.
"""
from pathlib import Path
import argparse, json, os, re, subprocess, tempfile


def function(source, name):
    pattern=rf'(?m)^\w[\w ]*\n{name}\([^\n]*\)\n\{{\n.*?^\}}'
    found=re.search(pattern,source,re.M|re.S)
    if not found:
        raise ValueError('Missing production function '+name)
    return found.group()


HARNESS=r'''
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <inttypes.h>
#define C_FLAG 1
#define UNUSED(x) x
static unsigned opcode,rmdat,cpu_reg,cpu_alu_op,operand,imm,result,waits;
static uint32_t cpu_data,cpu_dest,cpu_src;
static struct { uint16_t flags; } cpu_state;
static void wait_cycs(int c,int ignored) { waits+=c; }
static void do_mod_rm(void) { cpu_reg=(rmdat>>3)&7; }
static void read_ea(int ignored,int width) { cpu_data=operand; }
static uint16_t pfq_fetchw(void) { return imm; }
static uint8_t pfq_fetchb(void) { return imm; }
static void set_reg(unsigned reg,uint16_t value) { if(reg!=cpu_reg) abort(); result=value; }
#include "production.inc"
static uint64_t total[2],bad_product[2],bad_flags[2];
static int32_t sx16(unsigned x) { return (int32_t)(x^0x8000)-0x8000; }
static void test(unsigned op,unsigned source,unsigned value,unsigned reg,unsigned memory,unsigned flags) {
    unsigned k=(op==0x6b);
    opcode=op; rmdat=(memory?6:0xc3)|(reg<<3);
    operand=source; imm=value; cpu_state.flags=flags; waits=0; result=0xfeed;
    handle();
    int32_t factor=k ? ((int32_t)((value&255)^128)-128):sx16(value);
    int64_t product=(int64_t)sx16(source)*factor;
    unsigned expected_flags=(product < -32768 || product > 32767)?0x801:0;
    total[k]++;
    if(result!=(uint16_t)product) bad_product[k]++;
    if((cpu_state.flags&0x801)!=expected_flags) bad_flags[k]++;
}
int main(void) {
    static const unsigned edge[]={0,1,2,0x7f,0x80,0xff,0x100,0x3fff,0x4000,0x7fff,0x8000,0xff7f,0xff80,0xfffe,0xffff};
    static const unsigned factors[]={0,1,2,40,127,128,255,256,0x7fff,0x8000,0xff80,0xfffe,0xffff};
    /* Every word source, all destinations, register and memory handler forms. */
    for(unsigned op=0x69;op<=0x6b;op+=2)
    for(unsigned source=0;source<65536;source++)
    for(unsigned j=0;j<sizeof(factors)/sizeof(*factors);j++)
    for(unsigned reg=0;reg<8;reg++)
    for(unsigned memory=0;memory<2;memory++)
        test(op,source,factors[j],reg,memory,0x803);
    /* Every immediate, boundary sources and incoming clear CF/OF. */
    for(unsigned op=0x69;op<=0x6b;op+=2)
    for(unsigned value=0;value<(op==0x69?65536:256);value++)
    for(unsigned j=0;j<sizeof(edge)/sizeof(*edge);j++)
    for(unsigned reg=0;reg<8;reg++)
    for(unsigned memory=0;memory<2;memory++)
        test(op,edge[j],value,reg,memory,2);
    printf("{\"69\":{\"cases\":%" PRIu64 ",\"product_failures\":%" PRIu64 ",\"flag_failures\":%" PRIu64 "},"
           "\"6b\":{\"cases\":%" PRIu64 ",\"product_failures\":%" PRIu64 ",\"flag_failures\":%" PRIu64 "}}\n",
           total[0],bad_product[0],bad_flags[0],total[1],bad_product[1],bad_flags[1]);
    return (bad_product[0]||bad_product[1]||bad_flags[0]||bad_flags[1])?1:0;
}
'''


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('source',type=Path)
    ap.add_argument('--cc',default=os.environ.get('CC','gcc'))
    ap.add_argument('--work',type=Path)
    args=ap.parse_args()
    source=args.source.read_text(encoding='utf-8')
    names='sign_extend top_bit set_cf set_of set_af set_pf set_sf set_zf_ex set_zf set_pzs do_af set_apzs set_of_add add mul set_co_mul'.split()
    parts=[function(source,n)for n in names]
    at=source.index('\nexecx86_instruction(')
    cases='\n'.join(re.search(rf'(?m)^ +case 0x{op}:.*?^ +break;',source[at:],re.M|re.S).group()for op in ('69','6b'))
    parts.append('static void handle(void) { uint16_t immediate; int bits,handled=0; switch(opcode) {\n'+cases+'\n} if(!handled) abort(); }\n')
    with tempfile.TemporaryDirectory(dir=args.work)as tmp:
        tmp=Path(tmp)
        (tmp/'production.inc').write_text('\n\n'.join(parts)+'\n',encoding='utf-8',newline='\n')
        (tmp/'regression.c').write_text(HARNESS,encoding='utf-8',newline='\n')
        exe=tmp/('regression.exe'if os.name=='nt'else 'regression')
        subprocess.run([args.cc,'-std=gnu11','-O3','-fno-strict-aliasing',str(tmp/'regression.c'),'-o',str(exe)],check=True,timeout=90)
        run=subprocess.run([str(exe)],capture_output=True,text=True,timeout=180)
        print(run.stdout,end='')
        if run.stderr:
            print(run.stderr,end='')
        return run.returncode


if __name__=='__main__':
    raise SystemExit(main())
