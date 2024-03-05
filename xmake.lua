add_rules("mode.debug", "mode.release")

add_cxflags("-c -g -ffreestanding -nostdlib -mcmodel=large -m64 -include basedefs.h -Wall -Werror -fdata-sections -ffunction-sections")
add_cxxflags("-std=c++20 -fno-exceptions -fno-rtti")
set_optimize("smallest")

target("zero")
    set_kind("binary")
    add_includedirs("include/", "libs/")
    add_files("src/*.cpp", "src/*/*.cpp", "src/*/*/*.cpp", "src/*/*.S", "libs/modules.cpp")

    before_build(function (target) 
        --  编译需要使用nasm的源文件
        os.exec("nasm src/binaries/ap.asm -o src/binaries/ap.bin")

        --  将他们打包
        os.mkdir(target:objectdir().."/src/binaries")
        os.exec("g++ -c -g -ffreestanding -nostdlib -mcmodel=large -m64 src/binaries/container.S -o "..target:objectdir().."/src/binaries/container.S.o")
    end)
    
    on_link(function (target)
        print("链接内核中...")
        objectdir = target:objectdir()
        rundir = target:rundir()
        objectstr = ""
        for key,val in pairs(target:objectfiles()) do 
            objectstr = objectstr..val.." "
        end
        os.exec("g++ "..objectstr.."-flto -nostdlib -nostartfiles -Tlinker.ld -shared -Wl,-Bsymbolic,-gc-sections -o "..objectdir.."/zero.so")
        os.mkdir(rundir)
        os.exec("python gen_efiimage.py "..objectdir.."/zero.so "..target:rundir())
    end)
    
    on_run(function (target) 
        os.exec("python gen_gdbinit.py "..target:objectdir().."/zero.so")
        os.exec("qemu-system-x86_64 -enable-kvm -machine q35 -bios /usr/share/OVMF/OVMF_CODE.fd -net none -smp 2 -rtc base=localtime -serial stdio -m 128m -s -drive if=ide,format=raw,bus=0,unit=0,file=fat:rw:"..target:rundir())
    end)

