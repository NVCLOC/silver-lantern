import sys
k1=open(sys.argv[1],"rb").read(); k2=open(sys.argv[2],"rb").read()
d=bytearray(open(sys.argv[3],"rb").read())
for n in range(0x20,len(d)):
    i=n-0x20; d[n]^=k1[i%len(k1)]^k2[i%len(k2)]
open(sys.argv[4],"wb").write(d)
