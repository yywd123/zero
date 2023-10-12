import sys

initfile = open("gdbinit", "w")
initfile.writelines(
  "define setbase\n"
  "set $base =\n"
  "end\n"
  "define connect\n"
  "disconnect\n"
  "add-symbol-file " + sys.argv[1] + " -o $base\n"
  "tar rem :1234\n"
  "end"
)
