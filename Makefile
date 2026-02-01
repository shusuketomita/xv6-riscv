## kernel用でツールの選択設定を行い
## kernelを作成する時にはそのツールで実行するように設定する

## userプログラムを作成する時には別途ツールの選択を行い
## userプログラムを作成する時にはそのツールで実行する
## Kernel_~, USER_~みたいな感じ


#########################====KERNELのツール設定======########################
K=kernel
U=user

OBJS = \
  $K/entry.o \
  $K/start.o \
  $K/console.o \
  $K/printf.o \
  $K/uart.o \
  $K/kalloc.o \
  $K/spinlock.o \
  $K/string.o \
  $K/main.o \
  $K/vm.o \
  $K/proc.o \
  $K/swtch.o \
  $K/trampoline.o \
  $K/trap.o \
  $K/syscall.o \
  $K/sysproc.o \
  $K/bio.o \
  $K/fs.o \
  $K/log.o \
  $K/sleeplock.o \
  $K/file.o \
  $K/pipe.o \
  $K/exec.o \
  $K/sysfile.o \
  $K/kernelvec.o \
  $K/plic.o \
  $K/virtio_disk.o \
  $K/rand.o


ifndef TOOLPREFIX
TOOLPREFIX := $(shell if riscv64-unknown-elf-objdump -i 2>&1 | grep 'elf64-big' >/dev/null 2>&1; \
	then echo 'riscv64-unknown-elf-'; \
	elif riscv64-elf-objdump -i 2>&1 | grep 'elf64-big' >/dev/null 2>&1; \
	then echo 'riscv64-elf-'; \
	elif riscv64-linux-gnu-objdump -i 2>&1 | grep 'elf64-big' >/dev/null 2>&1; \
	then echo 'riscv64-linux-gnu-'; \
	elif riscv64-unknown-linux-gnu-objdump -i 2>&1 | grep 'elf64-big' >/dev/null 2>&1; \
	then echo 'riscv64-unknown-linux-gnu-'; \
	else echo "***" 1>&2; \
	echo "*** Error: Couldn't find a riscv64 version of GCC/binutils." 1>&2; \
	echo "*** To turn off this error, run 'gmake TOOLPREFIX= ...'." 1>&2; \
	echo "***" 1>&2; exit 1; fi)
endif

QEMU = qemu-system-riscv64

CC = $(TOOLPREFIX)gcc
AS = $(TOOLPREFIX)gas
LD = $(TOOLPREFIX)ld
OBJCOPY = $(TOOLPREFIX)objcopy
OBJDUMP = $(TOOLPREFIX)objdump

CFLAGS = -Wall -Werror -O -fno-omit-frame-pointer -ggdb -gdwarf-2
CFLAGS += -MD
CFLAGS += -mcmodel=medany
# CFLAGS += -ffreestanding -fno-common -nostdlib -mno-relax
CFLAGS += -fno-common -nostdlib
CFLAGS += -fno-builtin-strncpy -fno-builtin-strncmp -fno-builtin-strlen -fno-builtin-memset
CFLAGS += -fno-builtin-memmove -fno-builtin-memcmp -fno-builtin-log -fno-builtin-bzero
CFLAGS += -fno-builtin-strchr -fno-builtin-exit -fno-builtin-malloc -fno-builtin-putc
CFLAGS += -fno-builtin-free
CFLAGS += -fno-builtin-memcpy -Wno-main
CFLAGS += -fno-builtin-printf -fno-builtin-fprintf -fno-builtin-vprintf
CFLAGS += -I.
CFLAGS += $(shell $(CC) -fno-stack-protector -E -x c /dev/null >/dev/null 2>&1 && echo -fno-stack-protector)

# Disable PIE when possible (for Ubuntu 16.10 toolchain)
ifneq ($(shell $(CC) -dumpspecs 2>/dev/null | grep -e '[^f]no-pie'),)
CFLAGS += -fno-pie -no-pie
endif
ifneq ($(shell $(CC) -dumpspecs 2>/dev/null | grep -e '[^f]nopie'),)
CFLAGS += -fno-pie -nopie
endif

LDFLAGS = -z max-page-size=4096


#########################====USERのツール設定======########################
USER_TOOLPREFIX = riscv64-linux-gnu-


USER_CC = $(USER_TOOLPREFIX)gcc
USER_AS = $(USER_TOOLPREFIX)gas
USER_LD = $(USER_TOOLPREFIX)ld
USER_OBJCOPY = $(USER_TOOLPREFIX)objcopy
USER_OBJDUMP = $(USER_TOOLPREFIX)objdump

USER_CFLAGS = -Wall -Werror -O -fno-omit-frame-pointer -ggdb -gdwarf-2
USER_CFLAGS += -MD
USER_CFLAGS += -mcmodel=medany
USER_CFLAGS += -fno-common -nostdlib
USER_CFLAGS += -fno-builtin-strncpy -fno-builtin-strncmp -fno-builtin-strlen -fno-builtin-memset
USER_CFLAGS += -fno-builtin-memmove -fno-builtin-memcmp -fno-builtin-log -fno-builtin-bzero
USER_CFLAGS += -fno-builtin-strchr -fno-builtin-exit -fno-builtin-malloc -fno-builtin-putc
USER_CFLAGS += -fno-builtin-free
USER_CFLAGS += -fno-builtin-memcpy -Wno-main
USER_CFLAGS += -fno-builtin-printf -fno-builtin-fprintf -fno-builtin-vprintf
USER_CFLAGS += -I.
USER_CFLAGS += $(shell $(USER_CC) -fno-stack-protector -E -x c /dev/null >/dev/null 2>&1 && echo -fno-stack-protector)
USER_CFLAGS += -fpie


# max-page-size is not related to the depth of the paging.
USER_LDFLAGS = -z max-page-size=4096
USER_LDFLAGS += -pie
USER_LDFLAGS += -Wl,--hash-style=sysv

#########################====KERNELのビルド設定=========########################

$K/kernel: $(OBJS) $K/kernel.ld $U/initcode
	$(LD) $(LDFLAGS) -T $K/kernel.ld -o $K/kernel $(OBJS) 
	$(OBJDUMP) -S $K/kernel > $K/kernel.asm
	$(OBJDUMP) -t $K/kernel | sed '1,/SYMBOL TABLE/d; s/ .* / /; /^$$/d' > $K/kernel.sym

$U/initcode: $U/initcode.S
	$(CC) $(CFLAGS) -march=rv64g -nostdinc -I. -Ikernel -c $U/initcode.S -o $U/initcode.o
	$(LD) $(LDFLAGS) -N -e start -Ttext 0 -o $U/initcode.out $U/initcode.o
	$(OBJCOPY) -S -O binary $U/initcode.out $U/initcode
	$(OBJDUMP) -S $U/initcode.o > $U/initcode.asm

tags: $(OBJS) _init
	etags *.S *.c

#########################====USER PROGRAMとファイルシステムのビルド設定=========########################

# shared libs included in fs.img
USHLIBS = $U/printf.so $U/libg.so

$U/libg.pic.o: $U/libg.c
	$(USER_CC) $(USER_CFLAGS) -fPIC -c -o $@ $<

$U/libg.so: $U/libg.pic.o
	$(USER_CC) -nostdlib -shared -Wl,--hash-style=sysv -Wl,-soname,libg.so -o $@ $^
	$(USER_OBJDUMP) -S $@ > $U/libg.so.asm
	$(USER_OBJDUMP) -t $@ | sed '1,/SYMBOL TABLE/d; s/ .* / /; /^$$/d' > $U/libg.so.sym

# PIC object for shared lib (built from the same printf.c)
$U/printf.pic.o: $U/printf.c
	$(USER_CC) $(USER_CFLAGS) -fPIC -c -o $@ $<

# build shared object
$U/printf.so: $U/printf.pic.o
	$(USER_CC) -nostdlib -shared -Wl,--hash-style=sysv -Wl,-soname,printf.so -o $@ $^
	$(USER_OBJDUMP) -S $@ > $U/printf.so.asm
	$(USER_OBJDUMP) -t $@ | sed '1,/SYMBOL TABLE/d; s/ .* / /; /^$$/d' > $U/printf.so.sym

ULIB = $U/ulib.o $U/usys.o $U/umalloc.o

_%: %.o $(ULIB) $(USHLIBS)
	$(USER_CC) -nostdlib $(USER_LDFLAGS) -Wl,-T,$U/user.ld -o $@ $^ -Wl,-L,$U -Wl,-l:printf.so
	$(USER_OBJDUMP) -S $@ > $*.asm
	$(USER_OBJDUMP) -t $@ | sed '1,/SYMBOL TABLE/d; s/ .* / /; /^$$/d' > $*.sym

$U/t_gotvar.o: $U/t_gotvar.c
	$(USER_CC) $(USER_CFLAGS) -fpie -c -o $@ $<

$U/_t_gotvar: $U/t_gotvar.o $(ULIB) $U/printf.so $U/libg.so
	$(USER_CC) -nostdlib $(USER_LDFLAGS) -Wl,-T,$U/user.ld -o $@ \
	  $U/t_gotvar.o $(ULIB) \
	  -Wl,-L,$U -Wl,-l:printf.so -Wl,-l:libg.so
	$(USER_OBJDUMP) -S $@ > $U/t_gotvar.asm
	$(USER_OBJDUMP) -t $@ | sed '1,/SYMBOL TABLE/d; s/ .* / /; /^$$/d' > $U/t_gotvar.sym

$U/usys.S : $U/usys.pl
	perl $U/usys.pl > $U/usys.S

$U/usys.o : $U/usys.S
	$(USER_CC) $(USER_CFLAGS) -c -o $U/usys.o $U/usys.S


# $U/_forktest: $U/forktest.o $(ULIB)
# 	# forktest has less library code linked in - needs to be small
# 	# in order to be able to max out the proc table.
# 	$(USER_LD) $(USER_LDFLAGS) -N -e main -Ttext 0 -o $U/_forktest $U/forktest.o $U/ulib.o $U/usys.o
# 	$(USER_OBJDUMP) -S $U/_forktest > $U/forktest.asm

mkfs/mkfs: mkfs/mkfs.c $K/fs.h $K/param.h
	gcc -Werror -Wall -I. -o mkfs/mkfs mkfs/mkfs.c

# Prevent deletion of intermediate files, e.g. cat.o, after first build, so
# that disk image changes after first build are persistent until clean.  More
# details:
# http://www.gnu.org/software/make/manual/html_node/Chained-Rules.html
.PRECIOUS: %.o

UPROGS=\
	$U/_cat\
	$U/_echo\
	$U/_forktest\
	$U/_grep\
	$U/_init\
	$U/_kill\
	$U/_ln\
	$U/_ls\
	$U/_login\
	$U/_chmod\
	$U/_id\
	$U/_sudo\
	$U/_mkdir\
	$U/_rm\
	$U/_sh\
	$U/_stressfs\
	$U/_usertests\
	$U/_grind\
	$U/_wc\
	$U/_zombie\
	$U/_tthread\
	$U/_tblock\
	$U/_tsbrk\
	$U/_t_gotvar

fs.img: mkfs/mkfs README $(UPROGS) $(USHLIBS)
	mkfs/mkfs fs.img README $(UPROGS) $(USHLIBS)

-include kernel/*.d user/*.d

#########################======cleanの設定=======########################


clean: 
	rm -f *.tex *.dvi *.idx *.aux *.log *.ind *.ilg \
	*/*.o */*.d */*.asm */*.sym \
	$U/initcode $U/initcode.out $K/kernel fs.img \
	mkfs/mkfs .gdbinit \
        $U/usys.S \
	$(UPROGS)

# try to generate a unique GDB port
GDBPORT = $(shell expr `id -u` % 5000 + 25000)
# QEMU's gdb stub command line changed in 0.11
QEMUGDB = $(shell if $(QEMU) -help | grep -q '^-gdb'; \
	then echo "-gdb tcp::$(GDBPORT)"; \
	else echo "-s -p $(GDBPORT)"; fi)
ifndef CPUS
CPUS := 3
endif

# RAM size is expanded to 16GB from 128MB
QEMUOPTS = -machine virt -bios none -kernel $K/kernel -m 16GB -smp $(CPUS) -nographic
QEMUOPTS += -global virtio-mmio.force-legacy=false
QEMUOPTS += -drive file=fs.img,if=none,format=raw,id=x0
QEMUOPTS += -device virtio-blk-device,drive=x0,bus=virtio-mmio-bus.0

qemu: $K/kernel fs.img
	$(QEMU) $(QEMUOPTS)

.gdbinit: .gdbinit.tmpl-riscv
	sed "s/:1234/:$(GDBPORT)/" < $^ > $@

qemu-gdb: $K/kernel .gdbinit fs.img
	@echo "*** Now run 'gdb' in another window." 1>&2
	$(QEMU) $(QEMUOPTS) -S $(QEMUGDB)

