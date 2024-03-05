import os
import sys
import posixpath

elf_filepath = ""
outputdir = "./"

if len(sys.argv) == 1:
    elf_filepath = input("请输入目标的elf可执行文件路径: ")
else:
    elf_filepath = sys.argv[1]

if len(sys.argv) > 2:
    outputdir = sys.argv[2]

if not posixpath.exists(elf_filepath):
    print("该路径无效!")
    exit(-1)

unstrip_path = posixpath.abspath(outputdir + "/zero_unstrip.efi")
stripped_path = posixpath.abspath(outputdir + "/zero.efi")

os.system("objcopy -j .text -j .data -j .rela.dyn -j .reloc --target efi-app-x86_64 " +
          elf_filepath + " " + unstrip_path)
os.system("objcopy -R .reloc --strip-all " +
          unstrip_path + " " + stripped_path)

print("\n生成完成")
print("unstrip: " + unstrip_path)
print("stripped: " + stripped_path)
os.system("md5sum " + unstrip_path + " " +
          stripped_path + " > " + outputdir + "/md5sum")
