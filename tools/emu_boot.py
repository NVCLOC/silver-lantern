# Emulate the runtime from FIR load (0x800000) up to the jump into the usrInit clone,
# against the real 30D ROM; then verify the clone instruction-by-instruction.
import sys,struct
from unicorn import *; from unicorn.arm_const import *
from capstone import Cs,CS_ARCH_ARM,CS_MODE_ARM
rom=open(sys.argv[1],'rb').read(); img=open(sys.argv[2],'rb').read()
ROM=0xFF810000; u=Uc(UC_ARCH_ARM,UC_MODE_ARM); u.ctl_set_cpu_model(UC_CPU_ARM_946)
u.mem_map(0,0x02000000); u.mem_map(ROM,0x800000)            # RAM 32MB, ROM
u.mem_write(ROM,rom); u.mem_map(0xC0000000,0x01000000)      # IO (writes logged)
u.mem_write(0x800000,img)
io=[]; ev={}
def on_io(uc,acc,addr,size,val,ud):
    if acc==UC_MEM_WRITE: io.append((addr,val))
u.hook_add(UC_HOOK_MEM_WRITE,on_io,begin=0xC0000000,end=0xC0FFFFFF)
ramw=[]
def on_ram(uc,acc,addr,size,val,ud):
    if not (0x17E000<=addr<0x180000 or 0x1000<=addr<0x1900): ramw.append(addr)
u.hook_add(UC_HOOK_MEM_WRITE,on_ram,begin=0,end=0x01FFFFFF)
def on_code(uc,addr,size,ud):
    w=int.from_bytes(uc.mem_read(addr,4),'little')
    if (w&0x0F000F10)==0x0E000F10:   # mcr/mrc p15: not modelled; skip (checked vs ROM separately)
        ev.setdefault('cp15',0); ev['cp15']+=1; uc.reg_write(UC_ARM_REG_PC,addr+4); return
    if addr==0xFF8100BC:                      # ROM DMA copy: emulate result, return
        s=uc.reg_read(UC_ARM_REG_R0); d=uc.reg_read(UC_ARM_REG_R1); n=uc.reg_read(UC_ARM_REG_R2)*4
        ev['dma']=(s,d,n); uc.mem_write(d,bytes(uc.mem_read(s,n)))
        uc.reg_write(UC_ARM_REG_PC,uc.reg_read(UC_ARM_REG_LR))
    elif 0x17E000<=addr<0x180000 and 'clone' in ev and addr==ev['clone']:
        ev['jump_r0']=uc.reg_read(UC_ARM_REG_R0); uc.emu_stop()
    elif ROM<=addr and addr!=0xFF8100BC:
        ev['rom_exec']=addr; uc.emu_stop()
u.hook_add(UC_HOOK_CODE,on_code)
# find clone address from ELF symbol passed as argv[3]
ev['clone']=int(sys.argv[3],16)
u.emu_start(0x800000,0,count=2000000)
print("cp15 ops skipped:",ev.get('cp15'))
print("IO writes:",len(io)," first:",[(hex(a),hex(v)) for a,v in io[:3]]," last:",[(hex(a),hex(v)) for a,v in io[-3:]])
print("DMA:",{k:hex(v) for k,v in zip(('src','dst','len'),ev.get('dma',(0,0,0)))})
print("jumped to clone with r0 =",ev.get('jump_r0'), "| unexpected ROM exec:",hex(ev['rom_exec']) if 'rom_exec' in ev else None)
print("sp at jump: 0x%x"%u.reg_read(UC_ARM_REG_SP), "| RAM writes outside [0x170000,0x180000) and stack:", len(set(a&~0xfff for a in ramw if not (0x1900<=a<0xeef0))), "pages (excl. .data copy)")
# verify clone vs ROM
md=Cs(CS_ARCH_ARM,CS_MODE_ARM); C=ev['clone']; bad=0; diffs=[]
for i in range((0xFF810C64-0xFF810B6C)//4):
    ra=0xFF810B6C+4*i; ca=C+4*i
    rw=struct.unpack_from('<I',rom,ra-ROM)[0]; cw=struct.unpack('<I',bytes(u.mem_read(ca,4)))[0]
    if rw==cw: continue
    ri=next(md.disasm(struct.pack('<I',rw),ra),None); ci=next(md.disasm(struct.pack('<I',cw),ca),None)
    diffs.append((ra,ri.mnemonic+' '+ri.op_str if ri else hex(rw), ci.mnemonic+' '+ci.op_str if ci else hex(cw)))
for ra,r,c in diffs:
    same = r==c
    print("  %08x  ROM: %-28s CLONE: %s %s"%(ra,r,c,"(same target)" if same else ""))
