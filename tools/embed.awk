# data/*.scr -> a C byte array. written as numbers, so nothing in the data can need escaping.
# only printable ascii is allowed in; anything else stops the build with the file and line.
BEGIN {
  for (i = 32; i < 127; i++) ord[sprintf("%c", i)] = i
  print "// generated from data/*.scr by tools/embed.awk. do not edit."
  print "const char world_src[] = {"
}
{
  out = ""
  for (i = 1; i <= length($0); i++) {
    ch = substr($0, i, 1)
    if (!(ch in ord)) {
      print FILENAME ":" FNR ": not printable ascii at column " i > "/dev/stderr"
      bad = 1
      exit 1
    }
    out = out ord[ch] ","
  }
  print out "10,"
}
END {
  if (bad) exit 1
  print "0};"
}
