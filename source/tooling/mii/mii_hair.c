// The Wii hairstyle that looks most like one only the Switch has. The Switch's first 72 styles are the Wii's; the
// other 60 used to become one default style. Every style is drawn from the front, the side and the back into a small
// depth picture, from the console's own shapes, and the closest pictures win. Included by mii_parts.c.
enum { kHairGrid = 40, kHairStyles = 132, kWiiHair = 72 };

typedef struct {
  int16_t depth[3][kHairGrid][kHairGrid];  // front, side, back; 0 = no hair there
} HairView;

static void hair_plot(int16_t view[kHairGrid][kHairGrid], const float a[3], const float b[3], const float c[3]) {
  const float area = (b[0] - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (b[1] - a[1]);
  if (fabsf(area) < 1e-6f) return;
  float lo[2], hi[2];
  for (int k = 0; k < 2; k++) {
    lo[k] = fminf(a[k], fminf(b[k], c[k]));
    hi[k] = fmaxf(a[k], fmaxf(b[k], c[k]));
  }
  const int x0 = (int)fmaxf(lo[0], 0), y0 = (int)fmaxf(lo[1], 0);
  for (int y = y0; y < kHairGrid && (float)y <= hi[1]; y++)
    for (int x = x0; x < kHairGrid && (float)x <= hi[0]; x++) {
      const float px = (float)x + 0.5f, py = (float)y + 0.5f;
      const float u = ((px - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (py - a[1])) / area;
      const float v = ((b[0] - a[0]) * (py - a[1]) - (px - a[0]) * (b[1] - a[1])) / area;
      if (u < 0 || v < 0 || u + v > 1) continue;
      const float z = a[2] + u * (b[2] - a[2]) + v * (c[2] - a[2]);
      const int16_t d = (int16_t)(z < 1 ? 1 : z > 1000 ? 1000 : z);
      if (d > view[y][x]) view[y][x] = d;
    }
}

static bool hair_view(const Source* s, int style, bool mirrored, Mesh* m, HairView* out) {
  memset(out, 0, sizeof *out);
  const int parts[2] = {kFirstShape[kHair] + style, kFirstShape[kCap] + style};  // bald styles and hats have no hair mesh
  bool any = false;
  for (int part = 0; part < 2; part++) {
    if (!mesh_read(s, parts[part], false, m)) return false;
    for (int t = 0; t < m->triangles; t++) {
      float p[3][3][3];
      for (int c = 0; c < 3; c++) {
        const int16_t* v = m->p[m->tri[t].p[c]].v;
        // The Wii's 72 styles span 81 x 97 x 87 units of 1/256, centred 31 up and 9 back; some new ones are longer.
        const float scale = kHairGrid / (130.0f * 256), half = kHairGrid / 2.0f, deep = 500.0f / kHairGrid;
        const float x = (float)(mirrored ? -v[0] : v[0]) * scale + half;
        const float y = (float)(v[1] - 31 * 256) * scale + half, z = (float)(v[2] + 9 * 256) * scale + half;
        const float to[3][3] = {{x, y, z * deep}, {z, y, x * deep}, {x, y, (kHairGrid - z) * deep}};
        memcpy(p[c], to, sizeof to);
      }
      for (int k = 0; k < 3; k++) hair_plot(out->depth[k], p[0][k], p[1][k], p[2][k]);
      any = true;
    }
  }
  return any;
}

static long hair_distance(const HairView* a, const HairView* b) {
  static const int weight[3] = {3, 2, 1};  // a face is mostly seen from the front
  long sum = 0;
  for (int k = 0; k < 3; k++)
    for (int y = 0; y < kHairGrid; y++)
      for (int x = 0; x < kHairGrid; x++) {
        const int p = a->depth[k][y][x], q = b->depth[k][y][x];
        // Hair where the other has none counts most; a different depth counts by how much.
        sum += weight[k] * ((p == 0) != (q == 0) ? 200 : abs(p - q) > 100 ? 100 : abs(p - q));
      }
  return sum;
}

void mii_hair_closest(const uint8_t* shape, size_t bytes, int* style, int* flip, int count) {
  if (!shape || bytes < kShapeTable + kShapes * 88 || memcmp(shape, "NFSR\1\0\0\0", 8)) return;
  const Source s = {shape, NULL, bytes, 0};
  Mesh* m = malloc(sizeof *m);
  HairView *want = malloc(sizeof *want), *have = calloc(kWiiHair * 2, sizeof *have);
  bool drawn[kWiiHair * 2] = {false};
  if (m && want && have)
    for (int i = 0; i < kWiiHair * 2; i++) drawn[i] = hair_view(&s, i / 2, i & 1, m, &have[i]);
  for (int k = 0; m && want && have && k < count; k++) {
    if (style[k] < kWiiHair || style[k] >= kHairStyles || !hair_view(&s, style[k], false, m, want)) continue;
    int best = -1;
    long least = 0;
    for (int i = 0; i < kWiiHair * 2; i++) {
      if (!drawn[i]) continue;
      const long d = hair_distance(want, &have[i]);
      if (best >= 0 && d >= least) continue;
      least = d;
      best = i;
    }
    if (best < 0) continue;
    style[k] = best / 2;
    flip[k] = (flip[k] != 0) != ((best & 1) != 0);
  }
  free(m);
  free(want);
  free(have);
}
