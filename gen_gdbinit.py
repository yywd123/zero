import sys

initfile = open("gdbinit", "w")
initfile.writelines(
    "define connect\n"
    "disconnect\n"
    "add-symbol-file " + sys.argv[1] + " -o $base\n"
    "tar rem :1234\n"
    "end"
)
