#include <Arduino.h>
// DesertTank 3: 3D-танки в пустыне для M5Stack Cardputer ADV
// Библиотеки: M5Cardputer (1.1.0 или новее), M5Unified, M5GFX
#include <M5Cardputer.h>
#include <math.h>

const int W = 240, H = 135, N = 3, NP = 150;
const int VX = 7, VY = 8, VW = 170, VH = 119;        // смотровое окно
const float FOC = 150.0f, CAMH = 2.5f;

struct Tank  { float x, z, a, cool, boom, move, flash, smoke; int hp; float lift, vy, spin; };
struct Shell { float x, z, vx, vz, life; };
struct Pt    { float x, y, z; };
struct Part  { float x, y, z, vx, vy, vz, life, max, size; uint8_t type; };
enum { DUST, FIRE, SMOKE, DEBRIS };
typedef float P2[2];

M5Canvas cv(&M5Cardputer.Display);
Tank en[N];
Shell my, theirs[N];
Part parts[NP];
float px, pz, pa, reload, hurt, recoil, flashT, clockT, dustT;
float deadT, msgT, liftY, shown[N + 1];
int msgTank;
int hp, state, nextPart, CX = 92, HOR = 58;  // 0 заставка, 1 бой, 2 победа, 3 поражение, 4 гибель
uint32_t last;
const float rocks[14][2] = {{12,30},{-25,18},{40,-10},{-38,-30},{8,-45},{55,40},{-55,45},
                            {25,65},{-12,70},{65,-45},{-70,0},{30,-75},{-30,-68},{75,12}};

uint16_t rgb(int r, int g, int b) {
  r = constrain(r, 0, 255); g = constrain(g, 0, 255); b = constrain(b, 0, 255);
  return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
}
float wrapA(float a) { while (a > PI) a -= 2 * PI; while (a < -PI) a += 2 * PI; return a; }
float rnd(float a, float b) { return a + (b - a) * random(0, 1001) / 1000.0f; }

void spawn(int type, float x, float y, float z, float vx, float vy, float vz, float life, float size) {
  parts[nextPart] = {x, y, z, vx, vy, vz, life, life, size, (uint8_t)type};
  nextPart = (nextPart + 1) % NP;
}
void burst(int type, float x, float y, float z, int n, float speed, float life, float size) {
  for (int i = 0; i < n; i++)
    spawn(type, x + rnd(-.6f, .6f), y, z + rnd(-.6f, .6f), rnd(-speed, speed), rnd(0, speed),
          rnd(-speed, speed), life * rnd(.6f, 1.2f), size * rnd(.6f, 1.3f));
}
void explode(float x, float z) {
  burst(SMOKE, x, 1.5f, z, 16, 2.5f, 2.2f, 1.2f);
  burst(FIRE, x, 1.3f, z, 28, 6.0f, 0.8f, 1.0f);
  burst(DEBRIS, x, 1.5f, z, 18, 11.0f, 1.4f, 0.25f);
  burst(DUST, x, 0.3f, z, 12, 5.0f, 1.2f, 1.0f);
}

void newGame() {
  px = pz = pa = 0; hp = 100; reload = hurt = recoil = flashT = 0; my.life = 0;
  const float s[N][2] = {{3, 38}, {-35, 50}, {42, 34}};
  for (int i = 0; i < N; i++) {
    en[i] = {s[i][0], s[i][1], (float)PI, 3.0f + i * 1.5f, 0, 0, 0, 0, 3};
    theirs[i].life = 0;
  }
  for (int i = 0; i < NP; i++) parts[i].life = 0;
  deadT = msgT = liftY = 0; shown[0] = 100;
  for (int i = 0; i < N; i++) shown[i + 1] = 3;
}

Pt toCam(float x, float y, float z) {
  float dx = x - px, dz = z - pz, s = sinf(pa), c = cosf(pa);
  return {dx * c - dz * s, y, dx * s + dz * c};
}
int sx(const Pt &p) { return CX + (int)(FOC * p.x / p.z); }
int sy(const Pt &p) { return HOR - (int)(FOC * (p.y - CAMH) / p.z); }

void quad(int x0, int y0, int x1, int y1, int x2, int y2, int x3, int y3, uint16_t c) {
  cv.fillTriangle(x0, y0, x1, y1, x2, y2, c);
  cv.fillTriangle(x0, y0, x2, y2, x3, y3, c);
}
// полупрозрачный круг (пиксели через один) для пыли и дыма
void haze(int x, int y, int r, uint16_t c) {
  if (r > 16) r = 16;
  if (x < VX - r || x > VX + VW + r) return;
  for (int j = -r; j <= r; j++)
    for (int i = -r + ((x + y + j - r) & 1); i <= r; i += 2)
      if (i * i + j * j <= r * r) cv.drawPixel(x + i, y + j, c);
}

// выдавленный профиль (z, y) шириной x0..x1 в координатах танка: гусеницы, корпус, башня, ствол
void prism(const Tank &t, const P2 *pr, int n, float x0, float x1, int r, int g, int b) {
  Pt v[16];
  float s = sinf(t.a), c = cosf(t.a), mx = 0, my_ = 0, mz = 0;
  for (int i = 0; i < 2 * n; i++) {
    float lx = i < n ? x0 : x1, lz = pr[i % n][0], ly = pr[i % n][1];
    v[i] = toCam(t.x + lx * c + lz * s, ly + liftY, t.z - lx * s + lz * c);
    if (v[i].z < 1.2f) return;
    mx += v[i].x; my_ += v[i].y; mz += v[i].z;
  }
  mx /= 2 * n; my_ /= 2 * n; mz /= 2 * n;
  for (int f = 0; f < n + 2; f++) {
    int id[8], m = 0;
    if (f < n) { int k = (f + 1) % n; id[0] = f; id[1] = k; id[2] = k + n; id[3] = f + n; m = 4; }
    else for (int i = 0; i < n; i++) id[m++] = i + (f - n) * n;
    Pt a = v[id[0]], p = v[id[1]], q = v[id[2]];
    float ux = p.x - a.x, uy = p.y - a.y, uz = p.z - a.z, wx = q.x - a.x, wy = q.y - a.y, wz = q.z - a.z;
    float nx = uy * wz - uz * wy, ny = uz * wx - ux * wz, nz = ux * wy - uy * wx;
    if (nx * (a.x - mx) + ny * (a.y - my_) + nz * (a.z - mz) < 0) { nx = -nx; ny = -ny; nz = -nz; }
    if (nx * a.x + ny * (a.y - CAMH) + nz * a.z >= 0) continue;          // задняя грань
    float len = sqrtf(nx * nx + ny * ny + nz * nz) + 1e-6f;
    float lx = 0.5f * cosf(pa) - 0.3f * sinf(pa), lz = 0.5f * sinf(pa) + 0.3f * cosf(pa);   // солнце
    float lit = 0.62f + 0.55f * fmaxf(0, (nx * lx + ny * 0.8f + nz * lz) / len);
    if (t.hp <= 0) lit *= 0.35f;
    float fog = constrain((a.z - 25) / 110.0f, 0.0f, 0.5f);
    uint16_t col = rgb(r * lit * (1 - fog) + 200 * fog, g * lit * (1 - fog) + 165 * fog,
                       b * lit * (1 - fog) + 130 * fog);
    for (int i = 1; i + 1 < m; i++)
      cv.fillTriangle(sx(v[id[0]]), sy(v[id[0]]), sx(v[id[i]]), sy(v[id[i]]),
                      sx(v[id[i + 1]]), sy(v[id[i + 1]]), col);
    for (int i = 0; i < m; i++)
      cv.drawLine(sx(v[id[i]]), sy(v[id[i]]), sx(v[id[(i + 1) % m]]), sy(v[id[(i + 1) % m]]),
                  rgb(r * lit / 2, g * lit / 2, b * lit / 2));
  }
}

void track(const Tank &t, int side) {
  static const float pr[6][2] = {{-2.5f,.55f},{-2.0f,0},{2.0f,0},{2.6f,.6f},{2.2f,1.0f},{-2.2f,1.0f}};
  prism(t, pr, 6, side * 1.05f, side * 1.75f, 62, 58, 50);
  float s = sinf(t.a), c = cosf(t.a), lx = side * 1.77f;
  Pt o = toCam(t.x + lx * c, .5f, t.z - lx * s);
  Pt i = toCam(t.x + side * 1.0f * c, .5f, t.z - side * 1.0f * s);
  if (o.x * o.x + o.z * o.z > i.x * i.x + i.z * i.z) return;              // катки с дальней стороны не видны
  for (int w = -2; w <= 2; w++) {
    float lz = w * 0.92f;
    Pt p = toCam(t.x + lx * c + lz * s, .48f, t.z - lx * s + lz * c);
    if (p.z < 1.5f) continue;
    int r = (int)(FOC * .36f / p.z);
    cv.fillCircle(sx(p), sy(p), r, rgb(35, 32, 28));
    cv.fillCircle(sx(p), sy(p), r * 2 / 3, rgb(120, 112, 80));
    float ph = t.move * 3 + w;
    cv.drawLine(sx(p), sy(p), sx(p) + (int)(r * .6f * cosf(ph)), sy(p) + (int)(r * .6f * sinf(ph)), rgb(40, 36, 28));
  }
}

void drawTurret(const Tank &t, int r, int g, int b, bool toward) {
  static const float turr[6][2] = {{-1.35f,1.45f},{1.05f,1.45f},{1.3f,1.72f},{.6f,2.22f},{-.9f,2.28f},{-1.5f,1.9f}};
  static const float box_[4][2] = {{-2.0f,1.6f},{-1.4f,1.6f},{-1.4f,2.05f},{-1.95f,2.05f}};
  static const float mant[4][2] = {{.85f,1.6f},{1.55f,1.66f},{1.45f,2.06f},{.75f,2.12f}};
  static const float gun[4][2] = {{1.3f,1.75f},{4.4f,1.78f},{4.4f,1.96f},{1.3f,1.99f}};
  static const float ring[4][2] = {{2.7f,1.71f},{3.25f,1.71f},{3.25f,2.03f},{2.7f,2.03f}};
  static const float tip[4][2] = {{4.3f,1.7f},{4.85f,1.7f},{4.85f,2.04f},{4.3f,2.04f}};
  static const float cup[4][2] = {{-.85f,2.25f},{-.1f,2.25f},{-.2f,2.55f},{-.75f,2.55f}};
  bool wreck = t.hp <= 0;
  for (int pass = 0; pass < 2; pass++) {
    if ((pass == 1) == toward) {                     // ствол: до или после башни
      prism(t, gun, 4, -.13f, .13f, r, g, b);
      prism(t, ring, 4, -.2f, .2f, r - 15, g - 15, b - 10);
      prism(t, tip, 4, -.23f, .23f, 70, 75, 55);
      prism(t, mant, 4, -.45f, .45f, r - 8, g - 8, b - 6);
    }
    if (pass == 0) {
      if (toward) prism(t, box_, 4, -.7f, .7f, r - 25, g - 25, b - 15);
      prism(t, turr, 6, -.95f, .95f, r + 18, g + 18, b + 10);
      if (!toward) prism(t, box_, 4, -.7f, .7f, r - 25, g - 25, b - 15);
      prism(t, cup, 4, -.45f, .3f, r, g, b);
    }
  }
  if (wreck) return;
  float s = sinf(t.a), c = cosf(t.a);
  Pt a = toCam(t.x + .6f * c - 1.1f * s, 2.2f, t.z - .6f * s - 1.1f * c);   // антенна с флажком
  Pt e = toCam(t.x + .6f * c - 1.3f * s, 3.7f, t.z - .6f * s - 1.3f * c);
  if (a.z > 2 && e.z > 2) {
    cv.drawLine(sx(a), sy(a), sx(e), sy(e), rgb(35, 35, 30));
    int u = (int)(FOC * .5f / e.z) + 1, w = (int)(sinf(clockT * 9) * u / 3);
    cv.fillTriangle(sx(e), sy(e), sx(e) + u, sy(e) + u / 3 + w, sx(e), sy(e) + u * 2 / 3, rgb(220, 40, 30));
  }
}

void drawEnemy(const Tank &t, int idx) {
  Pt c = toCam(t.x, 1.0f, t.z);
  if (c.z < 3.0f || fabsf(c.x) > c.z * 0.9f + 4) return;
  const int body[N][3] = {{108,126,64}, {150,118,68}, {90,112,98}};
  int r = body[idx][0], g = body[idx][1], b = body[idx][2];
  static const float hull[7][2] = {{-2.4f,.65f},{1.9f,.55f},{2.85f,.95f},{2.5f,1.15f},{1.4f,1.48f},{-2.15f,1.48f},{-2.55f,1.15f}};
  static const float skirt[4][2] = {{-2.35f,.78f},{2.35f,.78f},{2.55f,1.12f},{-2.45f,1.12f}};
  static const float pipe[4][2] = {{-2.85f,.85f},{-2.4f,.85f},{-2.4f,1.1f},{-2.85f,1.1f}};
  cv.fillEllipse(sx(toCam(t.x, 0, t.z)), sy(toCam(t.x, 0, t.z)), (int)(FOC * 2.8f / c.z),
                 (int)(FOC * .55f / c.z), rgb(132, 98, 60));                     // тень
  Pt l = toCam(t.x - 1.4f * cosf(t.a), 0, t.z + 1.4f * sinf(t.a));
  Pt rr = toCam(t.x + 1.4f * cosf(t.a), 0, t.z - 1.4f * sinf(t.a));
  int farSide = (l.x * l.x + l.z * l.z > rr.x * rr.x + rr.z * rr.z) ? -1 : 1;
  Pt muz = toCam(t.x + 4.9f * sinf(t.a), 1.87f, t.z + 4.9f * cosf(t.a));
  bool toward = muz.z < c.z, wreck = t.hp <= 0;
  track(t, farSide);
  if (toward) prism(t, pipe, 4, -.8f, -.4f, 80, 55, 40);
  prism(t, hull, 7, -1.15f, 1.15f, r, g, b);
  if (!toward) { prism(t, pipe, 4, -.8f, -.4f, 80, 55, 40); prism(t, pipe, 4, .4f, .8f, 80, 55, 40); }
  track(t, -farSide);
  prism(t, skirt, 4, -farSide * 1.72f, -farSide * 1.86f, r - 12, g - 12, b - 8);
  if (!wreck) {
    float s = sinf(t.a), co = cosf(t.a);
    for (int k = -1; k <= 1; k += 2) {               // фары
      Pt h = toCam(t.x + k * .85f * co + 2.75f * s, 1.05f, t.z - k * .85f * s + 2.75f * co);
      if (toward && h.z > 2) cv.fillCircle(sx(h), sy(h), (int)(FOC * .13f / h.z), rgb(255, 240, 170));
    }
    drawTurret(t, r, g, b, toward);
  } else {                                           // башню срывает и она кувыркается
    Tank u = t;
    u.a += t.spin;
    float side = fminf(1.8f, fabsf(t.spin) * .4f);
    u.x += side; u.z -= side * .4f;
    liftY = t.lift - .35f;
    drawTurret(u, r, g, b, toward);
    liftY = 0;
    if (t.boom > .9f) {                              // ударная волна
      float rad = (1.8f - t.boom) * 12;
      Pt o = toCam(t.x, .1f, t.z);
      for (int k = 0; k < 2; k++)
        cv.drawEllipse(sx(o), sy(o), (int)(FOC * rad / o.z) - k * 2, (int)(FOC * rad * .22f / o.z) - k, rgb(255, 245, 200));
    }
  }
  if (t.flash > 0 && muz.z > 2) {
    int q = (int)(FOC * (0.5f + t.flash * 3) / muz.z), X = sx(muz), Y = sy(muz);
    cv.fillTriangle(X - q * 2, Y, X + q * 2, Y, X, Y - q / 2, rgb(255, 150, 20));
    cv.fillTriangle(X - q, Y + q, X + q, Y + q, X, Y - q * 2, rgb(255, 190, 40));
    cv.fillCircle(X, Y, q / 2 + 1, rgb(255, 250, 190));
  }
}

// номер и шкала над каждым живым врагом
void tags() {
  for (int i = 0; i < N; i++) {
    if (en[i].hp <= 0) continue;
    Pt p = toCam(en[i].x, 3.9f, en[i].z);
    if (p.z < 4 || fabsf(p.x) > p.z) continue;
    int X = sx(p), Y = sy(p) - 4;
    cv.setTextColor(rgb(120, 20, 10));
    cv.setCursor(X - 17, Y - 3); cv.print(i + 1);
    cv.fillRect(X - 9, Y - 2, 22, 5, rgb(20, 20, 15));
    for (int k = 0; k < en[i].hp; k++) cv.fillRect(X - 8 + k * 7, Y - 1, 6, 3, rgb(240, 55, 35));
  }
}

void drawRock(int i) {
  Pt p = toCam(rocks[i][0], 0, rocks[i][1]);
  if (p.z < 3) return;
  int u = (int)(FOC / p.z), X = sx(p), Y = sy(p);
  if (i % 3 == 0) {                                  // кактус
    uint16_t c = rgb(55, 115, 55), d = rgb(35, 80, 40);
    cv.fillRect(X - u / 4, Y - u * 3, u / 2 + 1, u * 3, c);
    cv.fillRect(X, Y - u * 3, u / 4, u * 3, d);
    cv.fillRect(X - u, Y - u * 2, u, u / 3 + 1, c);
    cv.fillRect(X - u, Y - u * 5 / 2, u / 3 + 1, u / 2, c);
    cv.fillRect(X, Y - u * 3 / 2, u, u / 3 + 1, d);
    cv.fillRect(X + u * 3 / 4, Y - u * 2, u / 3 + 1, u / 2, d);
  } else {
    quad(X - u * 2, Y, X - u, Y - u * 3 / 2, X, Y - u * 2, X, Y, rgb(190, 135, 85));
    quad(X, Y, X, Y - u * 2, X + u, Y - u, X + u * 2, Y, rgb(120, 78, 52));
    cv.fillTriangle(X - u / 2, Y, X, Y - u, X + u, Y, rgb(150, 100, 66));
  }
}

void drawPart(const Part &q) {
  Pt p = toCam(q.x, q.y, q.z);
  if (p.z < 2.5f) return;
  float age = 1 - q.life / q.max;
  int X = sx(p), Y = sy(p);
  if (q.type == FIRE) {
    int r = 1 + (int)(FOC * q.size * (1 - age * .5f) * .7f / p.z);
    cv.fillCircle(X, Y, r > 14 ? 14 : r, age < .25f ? rgb(255, 245, 170) : age < .55f ? rgb(255, 160, 25) : rgb(205, 55, 15));
  } else if (q.type == DEBRIS) {
    int r = 1 + (int)(FOC * q.size / p.z);
    cv.fillTriangle(X - r, Y, X + r, Y - r / 2, X, Y + r, rgb(45, 38, 30));
  } else {
    int r = 1 + (int)(FOC * q.size * (.5f + age) / p.z);
    int s = (int)(age * 70);
    haze(X, Y, r, q.type == DUST ? rgb(225, 195, 140) : rgb(50 + s, 45 + s, 45 + s));
    if (age < .6f) haze(X + 1, Y, r * 2 / 3, q.type == DUST ? rgb(240, 215, 165) : rgb(40 + s, 36 + s, 36 + s));
  }
}

void drawShell(const Shell &s, bool mine) {
  if (s.life <= 0) return;
  for (int k = 6; k >= 0; k--) {                     // трассер с хвостом
    Pt p = toCam(s.x - s.vx * k * .018f, 1.8f, s.z - s.vz * k * .018f);
    if (p.z < 2.5f) continue;
    int r = (int)(FOC * (.34f - k * .035f) / p.z) + (k == 0);
    if (r > 8) r = 8;
    if (k == 0) {
      int g = r + 2 + ((int)(clockT * 30) & 1);
      haze(sx(p), sy(p), g, mine ? rgb(255, 190, 40) : rgb(255, 50, 20));
      cv.fillCircle(sx(p), sy(p), r, rgb(255, 250, 200));
    } else cv.fillCircle(sx(p), sy(p), r, mine ? rgb(255, 200 - k * 20, 30) : rgb(255, 110 - k * 14, 20));
  }
}

void world() {
  for (int y = 0; y < HOR; y += 3) cv.fillRect(0, y, W, 3, rgb(60 + y * 5 / 2, 120 + y * 3 / 2, 215));
  int sunX = CX + (int)(wrapA(0.7f - pa) * FOC);
  haze(sunX, HOR - 36, 13, rgb(255, 235, 170));
  cv.fillCircle(sunX, HOR - 36, 7, rgb(255, 245, 205));
  for (int i = 0; i < 5; i++) {                      // облака
    float rel = wrapA(i * 1.35f + clockT * .008f - pa);
    if (fabsf(rel) > 1.2f) continue;
    int x = CX + (int)(rel * FOC), y = HOR - 34 - (i % 3) * 6;
    cv.fillEllipse(x, y, 17, 3, rgb(215, 225, 240));
    cv.fillEllipse(x + 6, y - 3, 8, 3, rgb(240, 243, 250));
  }
  for (int x = VX - 1; x < VX + VW + 1; x++) {       // горы: склоны освещены по-разному
    float t = pa + atanf((x - CX) / FOC);
    float f = 17 + 8 * sinf(3 * t) + 5 * fabsf(sinf(8 * t + 1)) + 2 * sinf(23 * t);
    float n = 7 + 4 * sinf(5 * t + 2) + 3 * fabsf(sinf(9 * t)) + sinf(31 * t);
    bool lf = 24 * cosf(3 * t) + 46 * cosf(23 * t) > 0, ln = 20 * cosf(5 * t + 2) + 31 * cosf(31 * t) > 0;
    cv.drawFastVLine(x, HOR - (int)f, (int)f, lf ? rgb(160, 115, 130) : rgb(130, 95, 120));
    cv.drawFastVLine(x, HOR - (int)f, 2, rgb(200, 160, 160));
    if (n > 0) cv.drawFastVLine(x, HOR - (int)n, (int)n, ln ? rgb(190, 118, 68) : rgb(150, 90, 58));
  }
  for (int y = HOR; y < H; y++) {                    // барханы: полосы движутся вместе с танком
    int k = y - HOR + 1;
    float d = FOC * CAMH / k;
    float wave = sinf((pz + d * cosf(pa)) * .35f) + sinf((px + d * sinf(pa)) * .27f);
    int s = d < 45 ? (int)(wave * 6) : 0;
    cv.drawFastHLine(0, y, W, rgb(196 + k / 2 + s, 150 + k * 2 / 3 + s, 92 + k / 2 + s / 2));
  }
  for (int i = -6; i <= 6; i++)
    for (int j = -6; j <= 6; j++) {
      int gx = (int)floorf(px / 7) + i, gz = (int)floorf(pz / 7) + j;
      uint32_t h = (uint32_t)(gx * 73856093) ^ (uint32_t)(gz * 19349663);
      Pt p = toCam(gx * 7 + (h % 7), 0, gz * 7 + ((h >> 8) % 7));
      if (p.z < 3 || p.z > 42) continue;
      int u = (int)(FOC * .3f / p.z);
      cv.fillEllipse(sx(p), sy(p), u + 1, u / 3, rgb(140, 102, 60));
      if (u > 2) cv.drawFastHLine(sx(p) - u / 2, sy(p) - u / 3, u, rgb(235, 205, 150));
    }
  // всё объёмное рисуем от дальнего к ближнему
  float od[14 + N], pd[NP];
  bool od_[14 + N] = {false}, pd_[NP] = {false};
  for (int i = 0; i < 14 + N; i++)
    od[i] = i < 14 ? toCam(rocks[i][0], 0, rocks[i][1]).z : toCam(en[i - 14].x, 0, en[i - 14].z).z;
  for (int i = 0; i < NP; i++) pd[i] = toCam(parts[i].x, 0, parts[i].z).z;
  for (int n = 0; n < 14 + N; n++) {
    int b = -1;
    for (int i = 0; i < 14 + N; i++) if (!od_[i] && (b < 0 || od[i] > od[b])) b = i;
    od_[b] = true;
    for (int i = 0; i < NP; i++)
      if (!pd_[i] && parts[i].life > 0 && pd[i] > od[b] + 1) { drawPart(parts[i]); pd_[i] = true; }
    if (b >= 14) drawEnemy(en[b - 14], b - 14); else drawRock(b);
  }
  for (int i = 0; i < NP; i++) if (!pd_[i] && parts[i].life > 0) drawPart(parts[i]);
  drawShell(my, true);
  for (int i = 0; i < N; i++) drawShell(theirs[i], false);
}

// своя пушка: смотрит почти прямо, откатывается при выстреле
void seg(float bx, float by, float mx, float my_, float t0, float t1, float w0, float w1) {
  float ax = mx - bx, ay = my_ - by, len = sqrtf(ax * ax + ay * ay);
  float nx = -ay / len, ny = ax / len;               // поперёк ствола, вправо-вверх
  if (nx < 0) { nx = -nx; ny = -ny; }
  float x0 = bx + ax * t0, y0 = by + ay * t0, x1 = bx + ax * t1, y1 = by + ay * t1;
  const float e[5] = {-1, -.55f, -.05f, .5f, 1};
  const uint16_t col[4] = {rgb(150, 168, 98), rgb(176, 192, 118), rgb(108, 126, 68), rgb(66, 79, 43)};
  for (int i = 0; i < 4; i++)
    quad(x0 + nx * w0 * e[i], y0 + ny * w0 * e[i], x1 + nx * w1 * e[i], y1 + ny * w1 * e[i],
         x1 + nx * w1 * e[i + 1], y1 + ny * w1 * e[i + 1], x0 + nx * w0 * e[i + 1], y0 + ny * w0 * e[i + 1], col[i]);
  uint16_t line = rgb(32, 40, 20);
  for (int i = -1; i <= 1; i += 2)
    cv.drawLine(x0 + nx * w0 * i, y0 + ny * w0 * i, x1 + nx * w1 * i, y1 + ny * w1 * i, line);
  cv.drawLine(x0 - nx * w0, y0 - ny * w0, x0 + nx * w0, y0 + ny * w0, line);
  cv.drawLine(x1 - nx * w1, y1 - ny * w1, x1 + nx * w1, y1 + ny * w1, line);
}

void cannon() {
  float k = recoil > 0 ? (recoil > .35f ? (.5f - recoil) / .15f : recoil / .35f) : 0;
  float bx = 128 + 9 * k, by = 140 + 14 * k, mx = 101 + 9 * k, my_ = 83 + 14 * k;
  seg(bx, by, mx, my_, 0.30f, 0.93f, 9.0f, 6.0f);    // ствол
  seg(bx, by, mx, my_, 0.58f, 0.74f, 9.5f, 8.5f);    // эжектор
  seg(bx, by, mx, my_, 0.91f, 1.07f, 8.5f, 8.5f);    // дульный тормоз
  cv.fillCircle((int)mx - 2, (int)my_ - 4, 3, rgb(14, 14, 10));
  seg(128, 140, 101, 83, 0.12f, 0.34f, 15.0f, 12.0f); // маска пушки
  seg(128, 140, 101, 83, -0.1f, 0.14f, 30.0f, 23.0f);
  for (int i = -1; i <= 1; i += 2) cv.fillCircle(128 + i * 17, 124 - i * 6, 2, rgb(190, 200, 140));
  if (recoil > .32f) {                               // вспышка
    int X = (int)mx - 5, Y = (int)my_ - 11, q = (int)((recoil - .32f) * 120) + 6;
    haze(X, Y, 16, rgb(255, 130, 20));
    cv.fillTriangle(X - q * 2, Y, X, Y - 6, X, Y + 6, rgb(255, 170, 30));
    cv.fillTriangle(X + q * 2, Y, X, Y - 6, X, Y + 6, rgb(255, 170, 30));
    cv.fillTriangle(X - q, Y - q * 2, X - 6, Y + 2, X + 5, Y - 3, rgb(255, 200, 50));
    cv.fillTriangle(X + q / 2, Y - q * 2, X - 4, Y - 2, X + 7, Y + 2, rgb(255, 200, 50));
    cv.fillCircle(X, Y, q / 2, rgb(255, 252, 210));
  } else if (reload > 0) {                           // дымок из ствола
    float a = 1.3f - reload;
    for (int i = 0; i < 4; i++)
      haze((int)mx - 6 - (int)(a * (4 + i * 6)), (int)my_ - 10 - (int)(a * (10 + i * 10)),
           3 + (int)(a * 7) - i, rgb(190 + i * 12, 185 + i * 12, 180 + i * 12));
  }
}

void bar(int x, int y, int w, int h, float val, float ghost, float max, uint16_t col) {
  cv.fillRect(x - 1, y - 1, w + 2, h + 2, rgb(14, 18, 12));
  cv.fillRect(x, y, (int)(w * ghost / max), h, rgb(255, 255, 220));   // «след» урона
  cv.fillRect(x, y, (int)(w * val / max), h, col);
  cv.drawFastHLine(x, y, (int)(w * val / max), rgb(210, 255, 210));
}

void hud() {
  uint16_t steel = rgb(52, 62, 48), dark = rgb(22, 26, 20), edge = rgb(125, 138, 105);
  cv.fillRect(0, 0, W, VY, steel);                   // броня вокруг квадратного окна
  cv.fillRect(0, VY + VH, W, H - VY - VH, steel);
  cv.fillRect(0, 0, VX, H, steel);
  cv.fillRect(VX + VW, 0, W - VX - VW, H, steel);
  for (int i = 0; i < 3; i++) cv.drawRect(VX - 1 - i, VY - 1 - i, VW + 2 + 2 * i, VH + 2 + 2 * i, i == 1 ? edge : dark);
  const int bolts[6][2] = {{2,2},{2,H-3},{47,2},{137,2},{47,H-3},{137,H-3}};
  for (auto &b : bolts) cv.fillCircle(b[0], b[1], 1, edge);

  const int RX = 209, RY = 28;                       // радар: верх = куда смотрит башня
  cv.fillCircle(RX, RY, 27, dark);
  cv.fillCircle(RX, RY, 25, rgb(8, 38, 16));
  cv.drawCircle(RX, RY, 25, rgb(60, 190, 80));
  cv.drawCircle(RX, RY, 13, rgb(30, 100, 45));
  cv.fillTriangle(RX, RY, RX - 13, RY - 21, RX + 13, RY - 21, rgb(22, 78, 34));     // сектор обзора
  for (int i = 0; i < 12; i++) {                     // шкала и стороны света вращаются
    float a = i * PI / 6 - pa;
    cv.drawLine(RX + (int)(22 * sinf(a)), RY - (int)(22 * cosf(a)),
                RX + (int)(25 * sinf(a)), RY - (int)(25 * cosf(a)), rgb(90, 220, 110));
  }
  const char *side[4] = {"N", "E", "S", "W"};
  for (int i = 0; i < 4; i++) {
    float a = i * PI / 2 - pa;
    cv.setTextColor(i == 0 ? rgb(255, 210, 60) : rgb(120, 200, 130));
    cv.setCursor(RX - 2 + (int)(17 * sinf(a)), RY - 3 - (int)(17 * cosf(a))); cv.print(side[i]);
  }
  float sw = clockT * 2.5f;
  cv.drawLine(RX, RY, RX + (int)(23 * sinf(sw)), RY - (int)(23 * cosf(sw)), rgb(100, 255, 120));
  cv.fillTriangle(RX - 3, RY + 3, RX + 3, RY + 3, RX, RY - 4, rgb(255, 255, 255));
  for (int i = 0; i < N; i++) {
    if (en[i].hp <= 0) continue;
    Pt p = toCam(en[i].x, 0, en[i].z);
    float d = sqrtf(p.x * p.x + p.z * p.z), q = d > 70 ? 21.0f / d : 21.0f / 70;
    int X = RX + (int)(p.x * q), Y = RY - (int)(p.z * q);
    cv.fillRect(X - 2, Y - 2, 5, 5, rgb(255, 60, 35));
    cv.drawPixel(X, Y, 0xFFFF);
  }

  uint16_t mine = hp > 50 ? rgb(70, 210, 70) : hp > 25 ? rgb(240, 190, 30) : rgb(235, 50, 30);
  cv.setTextColor(rgb(230, 240, 200));
  cv.setCursor(183, 58); cv.printf("YOU %d", hp);
  bar(184, 68, 51, 6, hp, shown[0], 100, mine);
  bar(184, 78, 51, 2, 1.3f - fmaxf(0, reload), 0, 1.3f, reload > 0 ? rgb(240, 160, 30) : rgb(90, 200, 255));
  for (int i = 0; i < N; i++) {                      // танки противника
    int y = 87 + i * 16;
    cv.setTextColor(en[i].hp > 0 ? rgb(255, 150, 120) : rgb(110, 110, 100));
    cv.setCursor(183, y); cv.printf("T%d", i + 1);
    if (en[i].hp > 0 || shown[i + 1] > .05f) {
      bar(198, y, 37, 7, en[i].hp > 0 ? en[i].hp : 0, shown[i + 1], 3, rgb(230, 55, 35));
      for (int k = 1; k < 3; k++) cv.drawFastVLine(198 + k * 37 / 3, y, 7, dark);
    } else { cv.setCursor(204, y); cv.print("DEAD"); }
  }
}

// гибель своего танка: огонь, трещины, красная пелена, закрывающиеся створки
void dying() {
  float k = fminf(1.0f, deadT / 2.4f);
  for (int i = 0; i < (int)(k * 14); i++) {          // трещины расходятся из точки удара
    float a = i * 2.4f, r = 30 + (i % 5) * 16;
    int mx = 68 + (int)(r * .5f * cosf(a)), my_ = 50 + (int)(r * .4f * sinf(a));
    cv.drawLine(68, 50, mx, my_, 0xFFFF);
    cv.drawLine(mx, my_, 68 + (int)(r * cosf(a + .2f)), 50 + (int)(r * sinf(a + .2f)), rgb(200, 220, 230));
  }
  for (int layer = 0; layer < 3; layer++)
    for (int x = VX; x < VX + VW; x += 11) {         // языки пламени
      float f = .6f + .4f * sinf(clockT * 13 + x * .37f + layer * 2);
      int h = (int)(k * (95 - layer * 28) * f), b = VY + VH;
      uint16_t c = layer == 0 ? rgb(200, 40, 10) : layer == 1 ? rgb(255, 130, 15) : rgb(255, 225, 80);
      cv.fillTriangle(x - 7, b, x + 12, b, x + (int)(6 * sinf(clockT * 9 + x)), b - h, c);
    }
  if (deadT < .25f) cv.fillRect(VX, VY, VW, VH, deadT < .1f ? 0xFFFF : rgb(255, 150, 40));
  if (deadT > 1.2f)
    for (int y = VY; y < VY + VH; y += 2)
      for (int x = VX + (y / 2 & 1); x < VX + VW; x += deadT > 1.9f ? 2 : 4) cv.drawPixel(x, y, rgb(110, 0, 0));
  if (deadT > 2.2f) {
    int c = (int)((deadT - 2.2f) / .8f * (VH / 2 + 1));
    cv.fillRect(VX, VY, VW, c, rgb(8, 8, 8));
    cv.fillRect(VX, VY + VH - c, VW, c, rgb(8, 8, 8));
  }
}

void render() {
  int shX = 0, shY = 0;
  if (state == 4) { int q = (int)(9 * fmaxf(0, 1 - deadT / 2.5f)); shX = (int)random(-q, q + 1); shY = (int)random(-q, q + 1); }
  if (recoil > 0) { shX = (int)random(-2, 3); shY = (int)(recoil * 18); }
  if (hurt > 0) { shX = (int)random(-5, 6); shY = (int)random(-4, 5); }
  CX = VX + VW / 2 + shX; HOR = 58 + shY;
  cv.setClipRect(VX, VY, VW, VH);
  world();
  tags();
  int ax = VX + VW / 2, ay = 58;                     // прицел
  uint16_t aim = reload > 0 ? rgb(90, 80, 70) : rgb(20, 60, 20);
  cv.drawCircle(ax, ay, 10, aim);
  cv.drawFastHLine(ax - 17, ay, 12, aim); cv.drawFastHLine(ax + 6, ay, 12, aim);
  cv.drawFastVLine(ax, ay + 4, 13, aim);
  cv.drawPixel(ax, ay, rgb(255, 0, 0));
  cannon();
  if (flashT > 0) haze(ax, ay, 16, rgb(255, 230, 150));
  if (hp < 60) { cv.drawLine(VX, 30, VX + 24, 42, 0xFFFF); cv.drawLine(VX + 24, 42, VX + 31, 33, 0xFFFF);
                 cv.drawLine(VX + 24, 42, VX + 20, 59, 0xFFFF); }
  if (hp < 30) { cv.drawLine(150, VY, 138, 27, 0xFFFF); cv.drawLine(138, 27, 149, 39, 0xFFFF);
                 cv.drawLine(138, 27, 118, 30, 0xFFFF); }
  if (state == 4) dying();
  if (msgT > 0 && state == 1) {                      // сообщение о победе над танком
    int y = VY + 4 - (msgT > 1.7f ? (int)((msgT - 1.7f) * 80) : 0);
    cv.fillRect(34, y, 116, 15, rgb(120, 20, 10));
    cv.drawRect(34, y, 116, 15, ((int)(clockT * 10) & 1) ? rgb(255, 230, 80) : 0xFFFF);
    cv.setTextColor(0xFFFF); cv.setCursor(43, y + 4); cv.printf("TANK %d DESTROYED!", msgTank);
  }
  cv.clearClipRect();
  hud();
  if (hurt > .15f) for (int i = 0; i < 4; i++) cv.drawRect(VX + i, VY + i, VW - 2 * i, VH - 2 * i, rgb(255, 30, 0));
  if (state == 2)                                    // салют
    for (int f = 0; f < 4; f++) {
      float a = fmodf(clockT * .8f + f * .27f, 1.0f);
      int x = 30 + f * 41, y = 20 + (f % 2) * 94;
      uint16_t c = f % 2 ? rgb(255, 220, 50) : rgb(90, 220, 255);
      for (int i = 0; i < 10; i++)
        cv.fillCircle(x + (int)(24 * a * cosf(i * .628f)), y + (int)(24 * a * sinf(i * .628f) + 8 * a * a), a < .6f ? 2 : 1, c);
    }
  if (state != 1 && state != 4) {
    cv.fillRect(18, 32, 148, 72, rgb(10, 12, 8));
    cv.drawRect(18, 32, 148, 72, rgb(255, 200, 60));
    cv.setTextColor(rgb(255, 210, 80));
    cv.setCursor(26, 39);
    cv.print(state == 0 ? "DESERT TANK 2" : state == 2 ? "VICTORY!" : "TANK DESTROYED");
    cv.setTextColor(rgb(255, 255, 255));
    cv.setCursor(26, 54); cv.print("; .  forward/back");
    cv.setCursor(26, 65); cv.print(",  / turn");
    cv.setCursor(26, 76); cv.print("SPACE fire");
    cv.setCursor(26, 90); cv.print("Press ENTER");
  }
  cv.pushSprite(0, 0);
}

void effects(float dt) {
  clockT += dt;
  if (recoil > 0) recoil -= dt;
  if (hurt > 0) hurt -= dt;
  if (flashT > 0) flashT -= dt;
  if (msgT > 0) msgT -= dt;
  for (int i = 0; i <= N; i++) {                     // «след» на шкалах догоняет здоровье
    float real = i == 0 ? hp : max(0, en[i - 1].hp), speed = i == 0 ? 22.0f : 1.4f;
    if (shown[i] > real) shown[i] = fmaxf(real, shown[i] - speed * dt);
  }
  for (int i = 0; i < N; i++) {                      // полёт сорванной башни
    Tank &t = en[i];
    if (t.hp > 0 || (t.lift <= 0 && t.vy <= 0)) continue;
    t.vy -= 11 * dt; t.lift += t.vy * dt; t.spin += 7 * dt;
    if (t.lift <= 0) { t.lift = 0; t.vy = 0; burst(DUST, t.x + 1.8f, .3f, t.z, 8, 3, .9f, .9f); }
  }
  if (state == 4) {
    deadT += dt;
    if (deadT < 1.8f && random(0, 2))
      burst(FIRE, px + sinf(pa) * 9 + rnd(-4, 4), rnd(.5f, 3), pz + cosf(pa) * 9 + rnd(-2, 2), 2, 3, .6f, .8f);
    if (deadT > 3.0f) state = 3;
  }
  for (int i = 0; i < NP; i++) {
    Part &q = parts[i];
    if (q.life <= 0) continue;
    q.life -= dt;
    q.x += q.vx * dt; q.y += q.vy * dt; q.z += q.vz * dt;
    if (q.type == DEBRIS) q.vy -= 14 * dt;
    else if (q.type == SMOKE || q.type == FIRE) { q.vx *= 1 - 1.5f * dt; q.vz *= 1 - 1.5f * dt; q.vy += 1.2f * dt; }
    else { q.vx *= 1 - 2 * dt; q.vz *= 1 - 2 * dt; q.vy *= 1 - 2 * dt; }
    if (q.y < 0) { q.y = 0; q.vy = 0; q.vx *= .5f; q.vz *= .5f; }
  }
}

void update(float dt, bool fw, bool bk, bool lf, bool rt, bool fire) {
  if (lf) pa -= 1.4f * dt;
  if (rt) pa += 1.4f * dt;
  pa = wrapA(pa);
  float v = (fw ? 9.0f : 0) - (bk ? 6.0f : 0);
  px = constrain(px + sinf(pa) * v * dt, -90.0f, 90.0f);
  pz = constrain(pz + cosf(pa) * v * dt, -90.0f, 90.0f);
  dustT -= dt;
  bool puff = dustT <= 0;
  if (puff) {
    dustT = .09f;
    if (v != 0 || lf || rt)                          // пыль из-под своих гусениц
      for (int s = -1; s <= 1; s += 2) {
        float d = rnd(6, 8), o = s * rnd(2.6f, 3.8f);
        spawn(DUST, px + sinf(pa) * d + cosf(pa) * o, .2f, pz + cosf(pa) * d - sinf(pa) * o,
              s * cosf(pa), rnd(.4f, 1.4f), -s * sinf(pa), .7f, .65f);
      }
  }
  if (reload > 0) reload -= dt;
  if (fire && reload <= 0) {
    my = {px, pz, sinf(pa) * 60, cosf(pa) * 60, 1.5f};
    reload = 1.3f; recoil = .5f;
    M5Cardputer.Speaker.tone(110, 180);
  }
  for (int st = 0; st < 4 && my.life > 0; st++) {
    my.x += my.vx * dt / 4; my.z += my.vz * dt / 4; my.life -= dt / 4;
    for (int i = 0; i < N; i++)
      if (en[i].hp > 0 && hypotf(my.x - en[i].x, my.z - en[i].z) < 2.8f) {
        my.life = -1;
        burst(FIRE, my.x, 1.7f, my.z, 12, 4, .45f, .7f);
        burst(DEBRIS, my.x, 1.7f, my.z, 8, 8, .9f, .18f);
        if (--en[i].hp == 0) {
          explode(en[i].x, en[i].z); en[i].boom = 1.8f; flashT = .12f;
          en[i].vy = 9; en[i].lift = .01f; msgT = 2.0f; msgTank = i + 1;
        }
        M5Cardputer.Speaker.tone(en[i].hp ? 500 : 60, en[i].hp ? 80 : 500);
        break;
      }
    if (my.life <= 0 && my.life > -.5f) burst(DUST, my.x, .3f, my.z, 12, 3.5f, 1.0f, 1.1f);   // промах
  }
  int alive = 0;
  bool booming = false;
  for (int i = 0; i < N; i++) {
    Tank &t = en[i];
    Shell &s = theirs[i];
    if (s.life > 0) {
      for (int st = 0; st < 4 && s.life > 0; st++) {
        s.x += s.vx * dt / 4; s.z += s.vz * dt / 4; s.life -= dt / 4;
        if (hypotf(s.x - px, s.z - pz) < 2.2f) {
          s.life = -1; hp -= 12; hurt = .4f;
          burst(SMOKE, px + sinf(pa) * 7, 1, pz + cosf(pa) * 7, 5, 2, .8f, .6f);
          M5Cardputer.Speaker.tone(70, 250);
        }
      }
      if (s.life <= 0 && s.life > -.5f) burst(DUST, s.x, .3f, s.z, 8, 3, .9f, 1.0f);
    }
    if (t.flash > 0) t.flash -= dt;
    t.smoke -= dt;
    if (t.hp < 3 && t.smoke <= 0) {                  // подбитые дымят, остовы горят
      t.smoke = t.hp <= 0 ? .16f : .32f / (3 - t.hp);
      spawn(SMOKE, t.x + rnd(-.5f, .5f), 2.0f, t.z + rnd(-.5f, .5f), .7f, rnd(1.2f, 2.2f), 0, 2.0f, .65f);
      if (t.hp <= 0) spawn(FIRE, t.x + rnd(-1, 1), 1.6f, t.z + rnd(-1, 1), 0, 1.5f, 0, .45f, .65f);
    }
    if (t.hp <= 0) {
      if (t.boom > 0) {
        float was = t.boom;
        t.boom -= dt; booming = true;
        if ((was > 1.3f && t.boom <= 1.3f) || (was > .8f && t.boom <= .8f)) {   // повторные взрывы
          burst(FIRE, t.x + rnd(-1.5f, 1.5f), 1.6f, t.z, 14, 4, .6f, .8f);
          burst(DEBRIS, t.x, 1.5f, t.z, 8, 9, 1.0f, .2f);
          M5Cardputer.Speaker.tone(80, 200);
        }
      }
      continue;
    }
    alive++;
    float dx = px - t.x, dz = pz - t.z, d = hypotf(dx, dz);
    float diff = wrapA(atan2f(dx, dz) + (d < 45 ? 0 : 0.5f * (i - 1)) - t.a);
    t.a = wrapA(t.a + constrain(diff, -.6f * dt, .6f * dt));
    if (d > 24) {
      t.x += sinf(t.a) * 3.5f * dt; t.z += cosf(t.a) * 3.5f * dt; t.move += dt;
      if (puff && random(0, 2))
        spawn(DUST, t.x - sinf(t.a) * 2.8f + rnd(-1.5f, 1.5f), .3f, t.z - cosf(t.a) * 2.8f,
              -sinf(t.a), rnd(.5f, 1.5f), -cosf(t.a), 1.1f, .9f);
    }
    t.cool -= dt;
    float aimErr = wrapA(atan2f(dx, dz) - t.a);
    if (t.cool <= 0 && fabsf(aimErr) < .15f && d < 60) {
      float a = t.a + rnd(-.04f, .04f);
      s = {t.x + sinf(a) * 5, t.z + cosf(a) * 5, sinf(a) * 26, cosf(a) * 26, 2.5f};
      t.cool = 2.8f + rnd(0, 1.8f); t.flash = .18f;
      burst(SMOKE, s.x, 1.8f, s.z, 4, 1.5f, .8f, .6f);
    }
  }
  if (hp <= 0) {
    hp = 0; state = 4; deadT = 0; my.life = 0;
    explode(px + sinf(pa) * 9, pz + cosf(pa) * 9);
    M5Cardputer.Speaker.tone(50, 900);
  }
  else if (!alive && !booming) state = 2;
}

void setup() {
  auto cfg = M5.config();
  M5Cardputer.begin(cfg, true);
  M5Cardputer.Display.setRotation(0);
  M5Cardputer.Speaker.setVolume(90);
  cv.setColorDepth(16);
  cv.createSprite(W, H);
  newGame();
  state = 0;
  last = millis();
}

void loop() {
  M5Cardputer.update();
  uint32_t now = millis();
  float dt = (now - last) / 1000.0f;
  if (dt < 0.033f) { delay(2); return; }
  if (dt > 0.1f) dt = 0.1f;
  last = now;
  auto &kb = M5Cardputer.Keyboard;
  auto &ks = kb.keysState();
  if (state == 1) {
    update(dt, kb.isKeyPressed(';'), kb.isKeyPressed('.'),
           kb.isKeyPressed(',') || kb.isKeyPressed('l'),
           kb.isKeyPressed('/') || kb.isKeyPressed('\''), ks.space || ks.opt);
  } else if (state != 4 && ks.enter) { newGame(); state = 1; }
  effects(dt);
  render();
}
