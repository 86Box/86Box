#!/usr/bin/env python3
"""Read-only inspection of Rendition ELF32 BE UC images in ZIP/files.
RDV-EVID-017: no decryption/guessing or code execution. Original files
are external inputs; generated JSON contains only metadata/hashes.
Usage: python inspect_uc.py all.zip > uc-summary.json
"""
import hashlib,json,struct,sys,zipfile
from pathlib import Path

def inspect(name,blob):
    if not blob.startswith(b'\x7fELF') or len(blob)<52:return None
    if blob[4]!=1 or blob[5]!=2:return None
    eh=struct.unpack_from('>HHIIIIIHHHHHH',blob,16)
    e_type,e_machine,e_version,entry,phoff,shoff,flags,ehsize,phentsize,phnum,shentsize,shnum,shstr=eh
    result=dict(file=name,sha256=hashlib.sha256(blob).hexdigest(),bytes=len(blob),
                elf_type=e_type,machine=f'0x{e_machine:04x}',entry=f'0x{entry:08x}',
                flags=f'0x{flags:08x}',segments=[])
    for i in range(min(phnum,1024)):
        off=phoff+i*phentsize
        if phentsize<32 or off+32>len(blob):
            result['truncated_program_headers']=True;break
        typ,fileoff,vaddr,paddr,filesz,memsz,pflags,align=struct.unpack_from('>IIIIIIII',blob,off)
        if typ==1:
            result['segments'].append(dict(offset=fileoff,phys_address=f'0x{paddr:08x}',
                file_bytes=filesz,memory_bytes=memsz,flags=f'0x{pflags:08x}',
                valid=fileoff+filesz<=len(blob)))
    return result

def read(path):
    if zipfile.is_zipfile(path):
        with zipfile.ZipFile(path) as z:
            for info in z.infolist():
                if info.filename.lower().endswith('.uc') and not info.is_dir():
                    yield info.filename,z.read(info)
    else:yield path.name,path.read_bytes()

def main():
    data=[]
    for x in sys.argv[1:]:
        for name,blob in read(Path(x)):
            item=inspect(name,blob)
            if item:data.append(item)
    unique=len({x['sha256'] for x in data})
    print(json.dumps(dict(images=len(data),unique_sha256=unique,
                          machine_3d32=sum(x['machine']=='0x3d32' for x in data),
                          images_metadata=data),indent=2))
if __name__=='__main__':main()
