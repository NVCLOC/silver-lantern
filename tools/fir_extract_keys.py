import re,sys
src=open(sys.argv[1]).read()
def tab(name):
    m=re.search(name+r"\[\]\s*=\s*\{(.*?)\};",src,re.S)
    return bytes(int(x,16) for x in re.findall(r"0X([0-9A-Fa-f]+)|(?<=[\s,{])0(?=[,\s}])",m.group(1)) if True) if False else bytes(int(t,16) if t else 0 for t in re.findall(r"0X([0-9A-Fa-f]+)|\b0\b",m.group(1)))
k1,k2=tab("crypt1"),tab("crypt2")
print(len(k1),len(k2))
open(sys.argv[2],"wb").write(k1); open(sys.argv[3],"wb").write(k2)
