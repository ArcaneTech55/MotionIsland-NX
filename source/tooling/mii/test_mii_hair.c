// test_mii_hair <ShapeMid.dat>: prints every style, the Wii style chosen for it and whether it is mirrored.
#include <stdio.h>
#include <stdlib.h>

#include "mii_parts.h"

int main(int argc, char** argv) {
  FILE* f = argc == 2 ? fopen(argv[1], "rb") : NULL;
  if (!f) return puts("usage: test_mii_hair <ShapeMid.dat>"), 1;
  fseek(f, 0, SEEK_END);
  const size_t size = (size_t)ftell(f);
  rewind(f);
  uint8_t* p = malloc(size);
  if (!p || fread(p, 1, size, f) != size) return puts("cannot read"), 1;
  fclose(f);
  int style[132], flip[132] = {0};
  for (int i = 0; i < 132; i++) style[i] = i;
  mii_hair_closest(p, size, style, flip, 132);
  for (int i = 0; i < 132; i++) printf("%d %d %d\n", i, style[i], flip[i]);
  return 0;
}
