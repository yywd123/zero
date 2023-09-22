target("zero")
    set_kind("binary")
    add_includedirs("include/")
    add_files("src/*.cpp") 
    add_cxflags("-c -g -Os -fpic -ffreestanding -nostdlib -mcmodel=large -m64 -fshort-wchar")
    add_cxxflags("-std=c++20 -fno-exceptions -fno-rtti")
    on_link(function (target)
        print("链接内核中...")
        objectdir = target:objectdir()
        rundir = target:rundir()
        objectstr = ""
        for key,val in pairs(target:objectfiles()) do 
            objectstr = objectstr..val.." "
        end
        os.exec("ld "..objectstr.." -nostdlib -Tlinker.ld -shared -Bsymbolic -o "..objectdir.."/zero.so")
        os.mkdir(rundir)
        os.exec("objcopy -j .text -j .data -j .reloc --target efi-app-x86_64 --strip-all "..objectdir.."/zero.so "..rundir.."/zero.unstrip.efi")
        os.exec("objcopy -R .reloc "..rundir.."/zero.unstrip.efi "..rundir.."/zero.efi")
    end)
    on_run(function (target) 
        os.exec("sudo kvm -bios /usr/share/OVMF/OVMF_CODE.fd -net none -smp 4 -rtc base=localtime -serial stdio -s -S -hda fat:rw:"..target:rundir())
    end)

