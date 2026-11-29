import pathlib,re,sys
p=pathlib.Path(sys.argv[1]); s=p.read_text()
for key,value in {"FF_CODE_PAGE":"437","FF_FS_NORTC":"1","FF_FS_TINY":"1","FF_USE_MKFS":"0","FF_FS_EXFAT":"0","FF_USE_LFN":"0"}.items():
    s,n=re.subn(r"(?m)^(#define\s+"+key+r"\s+)\d+",lambda m:m[1]+value,s)
    assert n==1,key
p.write_text(s)
