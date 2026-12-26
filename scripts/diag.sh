src=$PWD; cd "${BUILD}/native"; out=/opt/ci/rav; mkdir -p $out
exec 2>&1
G=$src/native/guest
C="-O2 -shared -nostdlib -fno-stack-protector -fno-builtin -w -D_UCRT -D__USE_MINGW_ANSI_STDIO=0"
shared=; for p in pixels blocks image math relief harmonics quaternion geometry lettering; do shared="$shared $G/raven-d3dx9/$p.c"; done
T="-lwindowscodecs -lole32 -lusp10 -lgdi32 -luser32 -luuid -ldxguid -lucrtbase -lkernel32 -lgcc"
for t in x86_64 i686; do
  if [ $t = i686 ]; then w=32 d=x86/ e=_DllMain@12 k=-Wl,--kill-at,--enable-stdcall-fixup; else w=64 d= e=DllMain k=; fi
  $t-w64-mingw32-gcc $C $k -Wl,--entry,$e -o ${d}d3dx10_43.dll $G/raven-d3dx11/d3dx10_43.def $G/raven-d3dx11/*.c $shared $G/raven-dwrite/crt.c -DDIRECT3D=10 -ld3d10 -ld3dcompiler_43 $T
  $t-w64-mingw32-gcc $C $k -Wl,--entry,$e -o ${d}d3dx9_43.dll $G/raven-d3dx9/d3dx9_43.def $G/raven-d3dx9/*.c $G/raven-xfile/*.c $G/raven-dwrite/crt.c $T
  mkdir -p prog$w; cp ${d}d3dx10_43.dll ${d}d3dx9_43.dll prog$w/
done
grep -h -A2 "native_d3dx10_x" $(find .. -name CTestTestfile.cmake) | grep -o 'ENVIRONMENT "[^"]*' | sort -u
three() { grep -h -A2 "native_d3dx10_x$1" $(find .. -name CTestTestfile.cmake) | grep -o 'RAVEN_D3D_DIRECTORY=[^;"]*' | head -1; }
export $(grep -h -A2 "native_d3dx10_x64" $(find .. -name CTestTestfile.cmake) | grep -o 'VK_DRIVER_FILES=[^;"]*' | head -1)
export RAVEN_PREFIX=$PWD/rav-prefix
while read name libs; do
  for a in x86_64 i686; do e=raven_entry dir=prog64; [ $a = i686 ] && e=_raven_entry dir=prog32; mkdir -p $dir
    $a-w64-mingw32-gcc -DSHOW_LINES -O1 -w -I$src/testdata/native_loader -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,$e -o $dir/$name-$a.exe $src/testdata/native_loader/${name}_client.c $src/native/guest/raven-dwrite/crt.c $libs -lkernel32 -lgcc || continue
    export $(three $([ $a = i686 ] && echo 32 || echo 64))
    timeout 100 ./raven --run-process --execution=native --timeout-ms=90000 --stdio=inherit $PWD/$dir/$name-$a.exe > $out/$a-$name.txt 2> $out/$a-$name.err
    tail -c 1500 $out/$a-$name.err
  done
done < $src/clients.txt
