add_rules("mode.debug", "mode.release")

add_cxflags("-c -g -fpic -ffreestanding -nostdlib -mcmodel=large -m64 -include basedefs.h -Wall -Werror")
add_cxxflags("-std=c++20 -fno-exceptions -fno-rtti")
set_optimize("aggressive")

target("zero")
    set_kind("binary")
    add_includedirs("include/")
    add_files("src/*.cpp")
    add_files("src/*/*.cpp") 
    add_files("src/*/*/*.cpp")
    add_files("src/*/*.S")

    before_build(function (target) 
        --  编译需要使用nasm的源文件
        os.exec("nasm src/binaries/ap.asm -o src/binaries/ap.bin")

        --  将他们打包
        os.mkdir(target:objectdir().."/src/binaries")
        os.exec("g++ -c -g -fpic -ffreestanding -nostdlib -mcmodel=large -m64 src/binaries/container.S -o "..target:objectdir().."/src/binaries/container.S.o")
    end)
    
    on_link(function (target)
        print("链接内核中...")
        objectdir = target:objectdir()
        rundir = target:rundir()
        objectstr = ""
        for key,val in pairs(target:objectfiles()) do 
            objectstr = objectstr..val.." "
        end
        os.exec("g++ "..objectstr.."-flto -nostdlib -Tlinker.ld -shared -Wl,-Bsymbolic -Wl,-gc-sections -o "..objectdir.."/zero.so")
        os.mkdir(rundir)
        os.exec("objcopy -j .text -j .data -j .reloc --target efi-app-x86_64 --strip-all "..objectdir.."/zero.so "..rundir.."/zero.unstrip.efi")
        os.exec("objcopy -R .reloc "..rundir.."/zero.unstrip.efi "..rundir.."/zero.efi")
    end)
    
    on_run(function (target) 
        os.exec("python gen_gdbinit.py "..target:objectdir().."/zero.so")
        os.exec("sudo kvm -bios /usr/share/OVMF/OVMF_CODE.fd -net none -smp 4 -rtc base=localtime -serial stdio -m 6g -s -hda fat:rw:"..target:rundir())
    end)

