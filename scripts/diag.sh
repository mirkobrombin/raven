src=$PWD; cd "${BUILD}/native"; out=/opt/ci/rav; mkdir -p $out
exec 2>&1
base=$(grep -o "crt=0x[0-9a-f]*" $src/clientbases.txt | tail -1 | cut -d= -f2)
x86_64-w64-mingw32-gcc -c -O2 -w -ffreestanding -fno-builtin $src/native/guest/raven-crt/ucrtbase.c -o crt64.o || exit
x86_64-w64-mingw32-gcc -shared -nostdlib -Wl,--entry,DllMain,--image-base,$base,--no-insert-timestamp -o ucrtbase.new crt64.o -lkernel32 -lgcc || exit
i686-w64-mingw32-gcc -c -O2 -w -ffreestanding -fno-builtin $src/native/guest/raven-crt/ucrtbase.c -o crt32.o || exit
i686-w64-mingw32-gcc -shared -nostdlib -Wl,--entry,_DllMain@12,--image-base,0x1fc00000,--no-insert-timestamp -o ucrtbase32.new crt32.o $src/native/guest/raven-crt/ucrtbase32.def -lkernel32 -lgcc || exit
find / -xdev -name ucrtbase.dll -path "*opt/ci*" 2>/dev/null
cp ucrtbase.new ucrtbase.dll; cp ucrtbase32.new ucrtbase32.dll; for f in $(find . -name ucrtbase.dll); do cp ucrtbase.new $f; done
export RAVEN_PREFIX=$PWD/rav-prefix
while read name libs; do
  for a in x86_64 i686; do e=raven_entry; [ $a = i686 ] && e=_raven_entry
    $a-w64-mingw32-gcc -DSHOW_LINES -O1 -w -I$src/testdata/native_loader -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,$e -o $name-$a.exe $src/testdata/native_loader/${name}_client.c $src/native/guest/raven-dwrite/crt.c $libs -lkernel32 -lgcc || continue
    timeout 100 ./raven --run-process --execution=native --timeout-ms=90000 --stdio=inherit $PWD/$name-$a.exe > $out/$a-$name.txt 2> $out/$a-$name.err
    tail -c 1500 $out/$a-$name.err
  done
done < $src/clients.txt
