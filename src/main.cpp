#include <Arduino.h>
// TURBO CRASH: псевдо-3D гонки для M5Stack Cardputer ADV
#include <M5Cardputer.h>
#include <math.h>

const int W = 240, H = 135, HOR = 56;
const int SEGS = 1000, DRAW = 80, NCAR = 6, NPART = 120, NJUNK = 40, LAPS = 2;
const float SEGL = 4.0f, TRACK_LEN = SEGS * SEGL;
const float RW = 6.0f;                      // половина ширины асфальта, м
const float RAIL = 8.0f;                    // отбойник
const float WALL = 8.4f;                    // стена туннеля
const float FOC = 150.0f, CAMH = 3.2f, BACK = 8.0f;
const float VMAX = 68.0f, VNITRO = 88.0f;

enum { F_RAILL = 1, F_RAILR = 2, F_TUN = 4, F_RAMP = 8 };
enum { TITLE, COUNT, RACE, DEAD, OVER, FINISH };
enum { DRIVE, SWERVE, WRECK };
enum { DUST, FIRE, SMOKE, SPARK };
enum { J_NONE, J_WHEEL, J_BODY, J_PANEL };

struct Car  { float dist, x, v, base, tx, vx, y, vy, timer, think; int mode; uint16_t col; };
struct Junk { float dist, x, y, vd, vx, vy, ang, spin, life; int type; uint16_t col; };
struct Part { float dist, x, y, vd, vx, vy, life, max, size; uint8_t type; };
struct Scr  { float x, y, s; };

M5Canvas cv(&M5Cardputer.Display);
float trY[SEGS + 1], trC[SEGS];
uint8_t trF[SEGS];
Car car[NCAR];
Junk junk[NJUNK];
Part part[NPART];
Scr scr[DRAW + 2];
float pDist, px, pv, py, pvy, pvx, steer, nitro, shake, safeT, stateT, clockT, bgX;
float mistakeT, msgT, scrapeT, dustT, frameDt;
int state = TITLE, lives, place, nextPart, nextJunk, lastCount;
bool braking, boosting, offroad, wasEnter;
const char *msg = "";
uint32_t last;

// ---------------- мелочи ----------------
float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
int clampi(int v, int a, int b) { return v < a ? a : (v > b ? b : v); }
float rnd(float a, float b) { return a + (b - a) * random(0, 1001) / 1000.0f; }
uint16_t rgb(int r, int g, int b) {
  r = clampi(r, 0, 255); g = clampi(g, 0, 255); b = clampi(b, 0, 255);
  return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
}
int segAt(float d) { int i = (int)floorf(d / SEGL) % SEGS; return i < 0 ? i + SEGS : i; }
float roadY(float d) {
  int i = segAt(d);
  float t = d / SEGL - floorf(d / SEGL);
  return trY[i] + (trY[i + 1] - trY[i]) * t;
}
float relDist(float d) {                    // расстояние до игрока с учётом кругов
  float r = fmodf(d - pDist, TRACK_LEN);
  if (r > TRACK_LEN / 2) r -= TRACK_LEN;
  if (r < -TRACK_LEN / 2) r += TRACK_LEN;
  return r;
}
float xLimit(int seg, int side) {           // где препятствие сбоку: side = -1 или 1
  if (trF[seg] & F_TUN) return WALL - 1.0f;
  if (trF[seg] & (side < 0 ? F_RAILL : F_RAILR)) return RAIL - 1.0f;
  return 999.0f;
}
void say(const char *s, float t) { msg = s; msgT = t; }
void beep(int f, int ms) { M5Cardputer.Speaker.tone(f, ms); }

// ---------------- трасса ----------------
void buildTrack() {
  // длина участка, поворот, перепад высоты (м), признаки
  struct S { int n; float curve, hill; uint8_t f; };
  const S s[] = {
    {60, 0, 0, 0},
    {70, .030f, 0, F_RAILL},
    {50, 0, 14, 0},
    {50, 0, -14, 0},
    {30, 0, 0, 0},                          // здесь трамплин
    {70, -.045f, 6, F_RAILR},
    {40, 0, -6, F_RAILL | F_RAILR},
    {80, 0, 0, F_TUN},
    {40, .020f, 10, 0},
    {60, .055f, 0, F_RAILL},
    {50, -.050f, -10, F_RAILR},
    {40, 0, 8, 0},
    {30, 0, -8, 0},                         // второй трамплин
    {70, -.025f, 0, F_TUN},
    {60, 0, 18, F_RAILL | F_RAILR},
    {60, .040f, -18, F_RAILL},
    {60, -.030f, 7, 0},
    {50, .030f, -7, F_RAILR},
    {30, 0, 0, 0},
  };
  int i = 0;
  float h = 0;
  for (unsigned k = 0; k < sizeof(s) / sizeof(s[0]) && i < SEGS; k++) {
    for (int j = 0; j < s[k].n && i < SEGS; j++, i++) {
      float t = (j + 0.5f) / s[k].n;
      float ease = clampf(sinf(t * 3.14159f) * 1.6f, 0, 1);   // плавный вход и выход
      trY[i] = h + s[k].hill * (0.5f - 0.5f * cosf(3.14159f * j / s[k].n));
      trC[i] = s[k].curve * ease;
      trF[i] = s[k].f;
    }
    h += s[k].hill;
  }
  for (; i < SEGS; i++) { trY[i] = h; trC[i] = 0; trF[i] = 0; }
  trY[SEGS] = trY[0];
  const int ramps[] = {215, 618, 975};
  for (int r = 0; r < 3; r++) trF[ramps[r]] |= F_RAMP;
}

// ---------------- частицы и обломки ----------------
void spawn(int type, float d, float x, float y, float vd, float vx, float vy, float life, float size) {
  part[nextPart] = {d, x, y, vd, vx, vy, life, life, size, (uint8_t)type};
  nextPart = (nextPart + 1) % NPART;
}
void burst(int type, float d, float x, float y, int n, float speed, float life, float size, float carry) {
  for (int i = 0; i < n; i++)
    spawn(type, d + rnd(-1, 1), x + rnd(-.7f, .7f), y + rnd(0, .5f), carry + rnd(-speed, speed),
          rnd(-speed, speed), rnd(0, speed), life * rnd(.6f, 1.2f), size * rnd(.6f, 1.3f));
}
void throwJunk(int type, float d, float x, float y, float vd, float vx, float vy, uint16_t col) {
  junk[nextJunk] = {d, x, y, vd, vx, vy, rnd(0, 6.28f), rnd(-12, 12), 9.0f, type, col};
  nextJunk = (nextJunk + 1) % NJUNK;
}
void explodeAt(float d, float x, float y, float v, uint16_t col) {
  burst(FIRE, d, x, y + .5f, 22, 6, .8f, 1.0f, v * .5f);
  burst(SMOKE, d, x, y + .8f, 12, 3, 1.8f, 1.1f, v * .3f);
  burst(SPARK, d, x, y + .8f, 14, 12, .8f, .15f, v * .6f);
  for (int i = 0; i < 4; i++)               // колёса разлетаются
    throwJunk(J_WHEEL, d + (i < 2 ? 1.5f : -1.0f), x + (i & 1 ? 1.0f : -1.0f), y + .5f,
              v * rnd(.35f, .85f), (i & 1 ? 1 : -1) * rnd(1, 5), rnd(4, 10), col);
  for (int i = 0; i < 2; i++)
    throwJunk(J_PANEL, d, x, y + 1.0f, v * rnd(.3f, .7f), rnd(-5, 5), rnd(5, 11), col);
}

void wreckCar(int i) {
  Car &c = car[i];
  if (c.mode == WRECK) return;
  c.mode = WRECK; c.timer = 9.0f;
  explodeAt(c.dist, c.x, c.y, c.v, c.col);
  throwJunk(J_BODY, c.dist, c.x, c.y + .3f, c.v * .55f, c.vx * .4f + rnd(-2, 2), rnd(4, 8), c.col);
  float r = relDist(c.dist);
  if (fabsf(r) < 120) beep(70, 450);
  if (r > 0 && r < 160 && state == RACE) say("CRASH AHEAD!", 1.5f);
}

void die() {
  if (state != RACE || safeT > 0) return;
  state = DEAD; stateT = 0; lives--; shake = 1.2f;
  uint16_t col = rgb(230, 30, 30);
  explodeAt(pDist, px, py, pv, col);
  throwJunk(J_BODY, pDist, px, py + .3f, pv * .3f, pvx * .3f, 7, col);
  pv = 0; boosting = false;
  beep(50, 900);
}

// ---------------- новая гонка ----------------
void newRace() {
  const uint16_t cols[NCAR] = {rgb(30, 110, 240), rgb(245, 200, 20), rgb(40, 190, 70),
                               rgb(170, 60, 210), rgb(245, 120, 20), rgb(230, 230, 235)};
  for (int i = 0; i < NCAR; i++) {
    float lane = (i % 3 - 1) * 4.0f;
    car[i] = {10.0f + i * 6.0f, lane, 0, 55.0f + i * 2.0f, lane, 0, 0, 0, 0, rnd(1, 3), DRIVE, cols[i]};
  }
  for (int i = 0; i < NJUNK; i++) junk[i].type = J_NONE;
  for (int i = 0; i < NPART; i++) part[i].life = 0;
  pDist = 0; px = 0; pv = py = pvy = pvx = steer = shake = safeT = bgX = 0;
  nitro = 1; lives = 3; place = NCAR + 1; msgT = 0; mistakeT = 7; lastCount = 4;
}
void respawn() {
  px = 0; pv = py = pvy = pvx = 0; safeT = 3.0f; state = RACE;
  for (int i = 0; i < NJUNK; i++)
    if (fabsf(relDist(junk[i].dist)) < 40) junk[i].type = J_NONE;
}

// ---------------- игрок ----------------
void updatePlayer(float dt, bool gas, bool brk, bool lf, bool rt, bool nit) {
  int seg = segAt(pDist);
  bool air = py > 0.02f;
  braking = brk;
  boosting = nit && nitro > 0 && gas && !brk;
  if (boosting) nitro -= dt * .33f; else nitro += dt * .07f;
  nitro = clampf(nitro, 0, 1);
  offroad = !air && fabsf(px) > RW && !(trF[seg] & F_TUN);

  float top = boosting ? VNITRO : VMAX;
  if (offroad) top = 24.0f;
  if (!air) {
    if (brk) pv -= 55 * dt;
    else if (gas && pv < top) pv += (boosting ? 42 : 24) * (1.1f - .6f * pv / VNITRO) * dt;
    else if (!gas) pv -= 8 * dt;
    if (pv > top) pv -= (offroad ? 40 : 14) * dt;
    pv -= (trY[seg + 1] - trY[seg]) * 1.5f * dt;            // в гору медленнее
  }
  pv = clampf(pv, 0, VNITRO);

  float want = (rt ? 1.0f : 0) - (lf ? 1.0f : 0);
  steer += clampf(want - steer, -7 * dt, 7 * dt);
  if (!air) {
    float grip = clampf(pv / 20.0f, 0, 1);
    px += steer * (offroad ? 7.0f : 11.0f) * grip * dt;
    px -= trC[seg] * (pv / VMAX) * (pv / VMAX) * 150.0f * dt;   // выносит из поворота
  }
  if (offroad && pv > 5) {                                  // занос на обочине
    pvx += rnd(-45, 45) * dt;
    shake = fmaxf(shake, .18f);
  }
  pvx -= pvx * clampf((offroad ? 1.2f : 4.0f) * dt, 0, 1);
  px += pvx * dt;

  dustT -= dt;
  if (dustT <= 0 && !air && pv > 4) {
    dustT = .05f;
    if (offroad) burst(DUST, pDist - 1.5f, px, .1f, 2, 2.5f, .7f, .7f, pv * .7f);
    else if (brk && pv > 25) burst(SMOKE, pDist - 1.8f, px, .1f, 1, 1, .4f, .5f, pv * .8f);
    else if (fabsf(steer) > .8f && fabsf(trC[seg]) > .03f && pv > 40)
      burst(SMOKE, pDist - 1.8f, px, .1f, 1, 1, .35f, .4f, pv * .8f);
  }

  // отбойники, стены, деревья
  int side = px < 0 ? -1 : 1;
  float lim = xLimit(seg, side);
  if (fabsf(px) > lim && py < 1.4f) {
    float hit = fabsf(steer) + fabsf(pvx) * .15f + fabsf(trC[seg]) * 12;
    px = side * (lim - .05f);
    if (pv > 43 && (hit > .45f || pv > 60) && safeT <= 0) { die(); return; }
    pvx = -side * (2.0f + pv * .08f);
    pv *= .82f; shake = .35f; steer *= .3f;
    burst(SPARK, pDist, px + side * .9f, .6f, 10, 9, .45f, .14f, pv * .85f);
    if (scrapeT <= 0) { beep(180, 90); scrapeT = .2f; }
  }
  if (fabsf(px) > 17) {                                     // деревья и скалы за обочиной
    px = side * 17;
    if (pv > 20 && safeT <= 0) { die(); return; }
    pv *= .6f;
  }

  // трамплины и полёт
  float step = pv * dt;
  for (float a = 0; a <= step; a += SEGL * .5f) {
    if (!air && (trF[segAt(pDist + a)] & F_RAMP) && fabsf(px) < 4.2f && pv > 15) {
      pvy = 3.0f + pv * .11f; py = .05f; air = true;
      say("JUMP!", .9f); beep(700, 120);
    }
  }
  if (air) {
    pvy -= 18 * dt; py += pvy * dt;
    if (py <= 0) {
      py = 0; pvy = 0; shake = .4f; beep(120, 100);
      burst(DUST, pDist, px, .1f, 12, 4, .6f, .8f, pv * .8f);
      if (fabsf(px) > RW + 1.0f && pv > 35) { die(); return; }
    }
  }
  pDist += step;
  bgX += trC[segAt(pDist)] * pv * dt * 18;
}

// ---------------- соперники ----------------
void updateCars(float dt) {
  mistakeT -= dt;
  int wrecks = 0;
  for (int i = 0; i < NCAR; i++) if (car[i].mode == WRECK) wrecks++;
  if (mistakeT <= 0 && state == RACE) {                     // кто-то впереди ошибается
    mistakeT = 1.0f;
    for (int k = 0, i = random(0, NCAR); k < NCAR; k++, i = (i + 1) % NCAR) {
      float r = relDist(car[i].dist);
      if (car[i].mode == DRIVE && r > 25 && r < 150 && wrecks < 2) {
        car[i].mode = SWERVE; car[i].timer = rnd(.6f, 1.1f);
        car[i].vx = car[i].x > 0 ? 8.0f : -8.0f;
        if (random(0, 3) == 0) car[i].vx = -car[i].vx;
        mistakeT = rnd(7, 13);
        break;
      }
    }
  }
  for (int i = 0; i < NCAR; i++) {
    Car &c = car[i];
    int seg = segAt(c.dist);
    float r = relDist(c.dist);
    if (c.mode == WRECK) {
      c.timer -= dt;
      c.v = 0;
      if (c.timer <= 0 && (r < -40 || r > 220)) {           // возвращается в гонку вне видимости
        if (r < -200) c.dist += -200 - r;
        c.mode = DRIVE; c.x = c.tx = (random(0, 3) - 1) * 4.0f; c.y = 0; c.vx = 0; c.v = c.base * .6f;
      } else if (c.timer <= -6) {
        c.dist -= r + 70;                                   // слишком долго на виду: отстал
      }
      continue;
    }
    float top = c.base - fabsf(trC[seg]) * 90;
    if (r > 180) top *= .72f;                               // чтобы гонка шла рядом с игроком
    else if (r > 60) top *= .90f;
    if (r < -120) top *= 1.22f;
    c.v += clampf(top - c.v, -25 * dt, (14 + i) * dt);

    if (c.mode == SWERVE) {
      c.timer -= dt;
      c.x += c.vx * dt;
      if (random(0, 2)) burst(SMOKE, c.dist - 1.5f, c.x, .2f, 1, 1, .6f, .7f, c.v * .75f);
      if (c.timer <= 0) wreckCar(i);
    } else {
      c.think -= dt;
      for (int j = 0; j < NCAR; j++) {                      // обгон друг друга
        if (j == i || car[j].mode == WRECK) continue;
        float d = relDist(car[j].dist) - r;
        if (d > 0 && d < 18 && fabsf(car[j].x - c.x) < 2.8f) {
          if (c.think <= .5f) { c.tx = c.x > 1 ? 0 : (c.x < -1 ? 0 : (i & 1 ? 4.0f : -4.0f)); c.think = 1.2f; }
          if (d < 7) c.v = fminf(c.v, car[j].v * .97f);
        }
      }
      for (int j = 0; j < NJUNK; j++) {                     // объезд обломков (не всегда успевают)
        if (junk[j].type == J_NONE || junk[j].y > 1.5f) continue;
        float d = relDist(junk[j].dist) - r;
        if (d > 8 && d < 40 && fabsf(junk[j].x - c.tx) < 2.5f) c.tx = junk[j].x > 0 ? -4.0f : 4.0f;
      }
      if (c.think <= 0) {
        c.think = rnd(1.5f, 4.0f);
        if ((i & 1) && r > 3 && r < 22) c.tx = clampf(px, -4.5f, 4.5f);   // вредные перекрывают дорогу
        else c.tx = (random(0, 3) - 1) * 4.0f;
      }
      if (fabsf(c.vx) > .5f) {                              // после толчка машину несёт
        c.x += c.vx * dt;
        c.vx -= c.vx * clampf(1.6f * dt, 0, 1);
        if (random(0, 3) == 0) burst(SMOKE, c.dist - 1.5f, c.x, .2f, 1, 1, .5f, .5f, c.v * .75f);
      } else c.x += clampf(c.tx - c.x, -5 * dt, 5 * dt);
      int side = c.x < 0 ? -1 : 1;
      float lim = xLimit(seg, side);
      if (fabsf(c.x) > lim) {
        c.x = side * lim;
        if (fabsf(c.vx) > 3.5f) wreckCar(i); else c.vx = 0;
      } else if (fabsf(c.x) > RW + 3.5f && fabsf(c.vx) > 2.0f) wreckCar(i);
    }
    if (c.mode == SWERVE) {
      int side = c.x < 0 ? -1 : 1;
      if (fabsf(c.x) > fminf(xLimit(seg, side), RW + 2.5f)) { c.x = side * fminf(xLimit(seg, side), RW + 2.5f); wreckCar(i); }
    }
    if (c.mode != WRECK) {
      if (c.y <= 0 && (trF[seg] & F_RAMP) && fabsf(c.x) < 4.2f && c.v > 15) { c.vy = 3.0f + c.v * .1f; c.y = .05f; }
      if (c.y > 0) { c.vy -= 18 * dt; c.y += c.vy * dt; if (c.y <= 0) { c.y = 0; c.vy = 0; } }
      for (int j = 0; j < NJUNK; j++)                       // соперник влетел в обломки
        if (junk[j].type != J_NONE && junk[j].type != J_PANEL && junk[j].life < 8.0f && c.y < 1 && junk[j].y < 1.2f &&
            fabsf(relDist(junk[j].dist) - r) < 2.2f && fabsf(junk[j].x - c.x) < 1.5f) { wreckCar(i); break; }
    }
    c.dist += c.v * dt;
  }
}

// ---------------- обломки и столкновения ----------------
void updateJunk(float dt) {
  for (int j = 0; j < NJUNK; j++) {
    Junk &q = junk[j];
    if (q.type == J_NONE) continue;
    q.life -= dt;
    if (q.life <= 0) { q.type = J_NONE; continue; }
    q.dist += q.vd * dt; q.x += q.vx * dt;
    q.vy -= 18 * dt; q.y += q.vy * dt;
    if (q.y <= 0) {
      q.y = 0;
      if (q.vy < -3) { q.vy = -q.vy * .5f; q.vd *= .75f; q.spin *= .7f; }
      else { q.vy = 0; q.vd -= q.vd * clampf(2.2f * dt, 0, 1); q.vx -= q.vx * clampf(3 * dt, 0, 1);
             if (q.vd < 4) q.spin *= .85f; }
      if (q.type == J_BODY && q.vd > 8 && random(0, 2)) burst(SPARK, q.dist, q.x, .2f, 2, 6, .4f, .12f, q.vd);
    }
    q.ang += q.spin * dt;
    float lim = (trF[segAt(q.dist)] & F_TUN) ? WALL - 1 : RAIL + 2;
    if (fabsf(q.x) > lim) { q.x = clampf(q.x, -lim, lim); q.vx = -q.vx * .6f; }
    if (q.type == J_BODY && q.life > 3 && random(0, 100) < 30) {
      spawn(SMOKE, q.dist, q.x + rnd(-.6f, .6f), q.y + 1.0f, q.vd, rnd(-.5f, .5f), rnd(1.5f, 3), 1.4f, .7f);
      spawn(FIRE, q.dist, q.x + rnd(-.8f, .8f), q.y + .7f, q.vd, 0, 1.5f, .35f, .55f);
    }
  }
}

void collide() {
  if (state != RACE) return;
  for (int i = 0; i < NCAR; i++) {
    Car &c = car[i];
    if (c.mode == WRECK) continue;
    float r = relDist(c.dist), dx = c.x - px;
    if (fabsf(r) > 4.4f || fabsf(dx) > 2.15f || fabsf(c.y - py) > 1.4f) continue;
    float closing = pv - c.v, side = dx >= 0 ? 1.0f : -1.0f;
    if (fabsf(dx) > 1.25f || fabsf(r) < 2.4f) {             // удар боком: можно вытолкнуть соперника
      float power = 5.0f + fabsf(steer) * 5.0f + fabsf(pvx);
      c.vx = side * power; c.v *= .95f;
      pvx = -side * 4.0f; pv *= .96f;
      px = c.x - side * 2.2f;
      shake = .3f; beep(220, 80);
      burst(SPARK, pDist, px + side * 1.1f, .7f, 8, 7, .4f, .13f, pv * .9f);
    } else if (r > 0) {                                     // въехал сзади
      if (closing > 24 && safeT <= 0) { wreckCar(i); die(); return; }
      c.v = fminf(VNITRO, c.v + closing * .6f + 3);
      pv = fmaxf(0, c.v - closing * .5f - 5);
      c.dist += 4.45f - r;
      c.vx = side * fmaxf(0, closing - 8) * .5f;
      shake = .35f; beep(160, 100);
      burst(SPARK, pDist + 2, px, .7f, 8, 6, .4f, .13f, pv);
    } else {                                                // соперник толкнул сзади
      pv = fminf(VNITRO, pv + 4); c.v = fmaxf(0, pv - 8); c.dist -= 4.45f + r; shake = .2f;
    }
  }
  for (int j = 0; j < NJUNK; j++) {
    Junk &q = junk[j];
    if (q.type == J_NONE || safeT > 0) continue;
    float r = relDist(q.dist);
    float wide = q.type == J_BODY ? 2.0f : 1.4f;
    if (fabsf(r) > 2.4f || fabsf(q.x - px) > wide || fabsf(q.y - py) > 1.2f) continue;
    if (q.type != J_PANEL && pv - q.vd > 28) { die(); return; }
    shake = .4f; beep(140, 120);
    pv *= q.type == J_PANEL ? .93f : .55f;
    pvx = px >= q.x ? 4.0f : -4.0f;
    if (q.type == J_BODY) { px = q.x + (px >= q.x ? 2.1f : -2.1f); }
    else { q.vd = pv + 12; q.vy = 5; q.vx = -pvx * 1.5f; q.spin = 10; q.dist += 3; }
  }
}

void update(float dt, bool gas, bool brk, bool lf, bool rt, bool nit) {
  clockT += dt; stateT += dt;
  if (msgT > 0) msgT -= dt;
  if (shake > 0) shake -= dt;
  if (safeT > 0) safeT -= dt;
  if (scrapeT > 0) scrapeT -= dt;
  if (state == TITLE) return;
  if (state == COUNT) {
    int left = 3 - (int)stateT;
    if (left < lastCount) { lastCount = left; beep(left > 0 ? 440 : 880, left > 0 ? 150 : 400); }
    if (stateT >= 3.0f) { state = RACE; say("GO!", 1.0f); }
    return;
  }
  const int sub = 3;                         // мелкие шаги, чтобы не проскочить препятствие
  for (int k = 0; k < sub; k++) {
    float h = dt / sub;
    if (state == RACE) updatePlayer(h, gas, brk, lf, rt, nit);
    else if (state == FINISH) updatePlayer(h, false, true, false, false, false);
    updateCars(h);
    updateJunk(h);
    collide();
  }
  for (int i = 0; i < NPART; i++) {
    Part &p = part[i];
    if (p.life <= 0) continue;
    p.life -= dt;
    p.dist += p.vd * dt; p.x += p.vx * dt; p.y += p.vy * dt;
    float k = clampf((p.type == SPARK ? .5f : 2.5f) * dt, 0, 1);
    p.vd -= p.vd * k; p.vx -= p.vx * k;
    if (p.type == SPARK) p.vy -= 16 * dt; else if (p.type != DUST) p.vy += 1.0f * dt; else p.vy -= p.vy * k;
    if (p.y < 0) { p.y = 0; p.vy = 0; }
  }
  if (state == RACE) {
    place = 1;
    for (int i = 0; i < NCAR; i++) if (car[i].dist > pDist) place++;
    int lap = (int)(pDist / TRACK_LEN), prev = (int)((pDist - pv * dt) / TRACK_LEN);
    if (pDist >= TRACK_LEN * LAPS) { state = FINISH; stateT = 0; beep(880, 600); }
    else if (lap > prev) { say("FINAL LAP!", 1.8f); beep(660, 250); }
  }
}

// ---------------- рисование ----------------
void quad(int x0, int y0, int x1, int y1, int x2, int y2, int x3, int y3, uint16_t c) {
  cv.fillTriangle(x0, y0, x1, y1, x2, y2, c);
  cv.fillTriangle(x0, y0, x2, y2, x3, y3, c);
}
// четырёхугольник в метрах относительно точки (ox, oy) на экране, с наклоном
void rq(float ox, float oy, float s, float ang, const float *p, uint16_t c) {
  int X[4], Y[4];
  float ca = cosf(ang), sa = sinf(ang);
  for (int i = 0; i < 4; i++) {
    float x = p[i * 2], y = p[i * 2 + 1] - .65f;
    X[i] = (int)clampf(ox + (x * ca - y * sa) * s, -600, 800);
    Y[i] = (int)clampf(oy - (x * sa + y * ca + .65f) * s, -600, 700);
  }
  quad(X[0], Y[0], X[1], Y[1], X[2], Y[2], X[3], Y[3], c);
}
void box(float ox, float oy, float s, float ang, float x0, float y0, float x1, float y1, uint16_t c) {
  const float p[8] = {x0, y0, x1, y0, x1, y1, x0, y1};
  rq(ox, oy, s, ang, p, c);
}
uint16_t shade(uint16_t c, float k) {
  return rgb((int)(((c >> 11) << 3) * k), (int)((((c >> 5) & 63) << 2) * k), (int)(((c & 31) << 3) * k));
}
void drawCar(float ox, float oy, float s, uint16_t col, float ang, float lean, bool stop, bool flame, bool wheels) {
  if (s * 2.2f < 5) { cv.fillRect((int)(ox - s), (int)(oy - s * 1.2f), (int)(2 * s) + 1, (int)(s * 1.2f) + 1, col); return; }
  uint16_t tire = rgb(20, 20, 24), dark = shade(col, .55f), light = shade(col, 1.25f);
  if (wheels) {
    box(ox, oy, s, ang, -1.18f, 0, -.68f, .62f, tire);
    box(ox, oy, s, ang, .68f, 0, 1.18f, .62f, tire);
  }
  const float body[8] = {-1.08f, .28f, 1.08f, .28f, 1.0f, .92f, -1.0f, .92f};
  rq(ox, oy, s, ang, body, col);
  box(ox, oy, s, ang, -1.0f, .28f, 1.0f, .46f, dark);
  const float cab[8] = {-.82f, .92f, .82f, .92f, .56f + lean, 1.45f, -.56f + lean, 1.45f};
  rq(ox, oy, s, ang, cab, dark);
  const float glass[8] = {-.68f, .98f, .68f, .98f, .48f + lean, 1.34f, -.48f + lean, 1.34f};
  rq(ox, oy, s, ang, glass, rgb(70, 130, 175));
  const float shine[8] = {-.40f, 1.0f, -.10f, 1.0f, .12f + lean, 1.32f, -.14f + lean, 1.32f};
  rq(ox, oy, s, ang, shine, rgb(150, 210, 240));
  uint16_t lamp = stop ? rgb(255, 60, 40) : rgb(150, 0, 0);
  box(ox, oy, s, ang, -.95f, .60f, -.48f, .80f, lamp);
  box(ox, oy, s, ang, .48f, .60f, .95f, .80f, lamp);
  if (s > 6) {
    box(ox, oy, s, ang, -.34f, .52f, .34f, .72f, rgb(235, 235, 215));
    box(ox, oy, s, ang, -.78f, .92f, -.66f, 1.10f, tire);
    box(ox, oy, s, ang, .66f, .92f, .78f, 1.10f, tire);
    box(ox, oy, s, ang, -1.12f, 1.06f, 1.12f, 1.17f, light);   // антикрыло
    box(ox, oy, s, ang, -.62f, .18f, -.42f, .32f, rgb(110, 110, 120));
    box(ox, oy, s, ang, .42f, .18f, .62f, .32f, rgb(110, 110, 120));
  }
  if (flame)
    for (int k = -1; k <= 1; k += 2) {
      int fx = (int)(ox + k * .52f * s), fy = (int)(oy - .22f * s);
      cv.fillCircle(fx, fy, (int)(s * rnd(.14f, .28f)) + 1, rgb(255, 150, 20));
      cv.fillCircle(fx, fy, (int)(s * .1f) + 1, rgb(200, 240, 255));
    }
}
void drawJunk(const Junk &q, float ox, float oy, float s) {
  if (q.type == J_BODY) {
    float a = (q.y > .2f || q.vd > 3) ? q.ang : .35f * sinf(q.col * 1.0f);
    drawCar(ox, oy, s, q.life < 7 ? shade(q.col, .45f) : q.col, a, .15f, false, false, false);
  } else if (q.type == J_WHEEL) {
    int r = (int)(.42f * s) + 1, cy = (int)(oy - .42f * s);
    float flat = (q.y > .05f || q.vd > 3) ? .35f + .65f * fabsf(cosf(q.ang * .7f)) : .8f;
    cv.fillEllipse((int)ox, cy, (int)(r * flat) + 1, r, rgb(15, 15, 18));
    cv.fillEllipse((int)ox, cy, (int)(r * flat * .5f), r / 2, rgb(185, 185, 195));
    if (r > 3) cv.drawLine((int)ox, cy, (int)(ox + cosf(q.ang * 2) * r * flat * .5f), (int)(cy + sinf(q.ang * 2) * r * .5f), rgb(60, 60, 70));
  } else {
    box(ox, oy, s, q.ang, -.5f, .5f, .55f, .8f, q.col);
  }
}
void drawPart(const Part &p, float ox, float oy, float s) {
  float k = p.life / p.max;
  float size = p.size * ((p.type == SMOKE || p.type == DUST) ? (1.7f - k) : 1.0f);
  int r = clampi((int)(size * s), 0, 22), X = (int)ox, Y = (int)(oy - p.y * s);
  if (X < -30 || X > W + 30) return;
  uint16_t c;
  if (p.type == FIRE) c = k > .65f ? rgb(255, 245, 150) : (k > .35f ? rgb(255, 150, 20) : rgb(200, 50, 10));
  else if (p.type == SMOKE) { int g = 60 + (int)(110 * (1 - k)); c = rgb(g, g, g); }
  else if (p.type == DUST) c = rgb(205 - (int)(20 * k), 175 - (int)(20 * k), 120);
  else c = k > .5f ? rgb(255, 255, 190) : rgb(255, 170, 40);
  if (r < 1) cv.drawPixel(X, Y, c); else cv.fillCircle(X, Y, r, c);
}
void drawProp(int seg, float ox, float oy, float s, int side) {
  int kind = (seg * 7 + (side > 0 ? 3 : 0)) % 4;
  if (fabsf(trC[seg]) > .028f && ((side > 0) == (trC[seg] < 0))) {       // знак поворота
    box(ox, oy, s, 0, -.1f, 0, .1f, 1.2f, rgb(90, 90, 90));
    box(ox, oy, s, 0, -1.1f, 1.2f, 1.1f, 2.6f, rgb(250, 210, 20));
    float d = trC[seg] > 0 ? 1.0f : -1.0f;
    const float arrow[8] = {-.5f * d, 1.4f, .6f * d, 1.9f, -.5f * d, 2.4f, -.1f * d, 1.9f};
    rq(ox, oy, s, 0, arrow, rgb(20, 20, 20));
    return;
  }
  if (kind < 2) {                           // пальма
    box(ox, oy, s, 0, -.2f, 0, .2f, 4.0f, rgb(125, 80, 40));
    for (int k = 0; k < 5; k++) {
      float a = k * 1.35f - 2.7f;
      const float leaf[8] = {0, 4.2f, sinf(a) * 1.3f, 4.2f + cosf(a) * 1.2f + .3f, sinf(a) * 2.4f, 4.0f + cosf(a) * 1.0f - .4f, sinf(a) * 1.1f, 3.8f + cosf(a) * .6f};
      rq(ox, oy, s, 0, leaf, k & 1 ? rgb(30, 130, 40) : rgb(50, 160, 50));
    }
  } else if (kind == 2) {                   // кактус
    box(ox, oy, s, 0, -.35f, 0, .35f, 3.0f, rgb(45, 125, 55));
    box(ox, oy, s, 0, -1.3f, 1.2f, -.3f, 1.65f, rgb(45, 125, 55));
    box(ox, oy, s, 0, -1.3f, 1.6f, -.85f, 2.5f, rgb(45, 125, 55));
    box(ox, oy, s, 0, .3f, 1.6f, 1.2f, 2.0f, rgb(35, 105, 45));
    box(ox, oy, s, 0, .8f, 2.0f, 1.2f, 2.8f, rgb(35, 105, 45));
  } else {                                  // скала
    const float a[8] = {-1.8f, 0, 1.7f, 0, 1.0f, 1.5f, -.7f, 2.1f};
    rq(ox, oy, s, 0, a, rgb(150, 105, 75));
    const float b[8] = {-.7f, 2.1f, 1.0f, 1.5f, .3f, 0, -.5f, .2f};
    rq(ox, oy, s, 0, b, rgb(180, 135, 95));
  }
}

void drawSky() {
  for (int i = 0; i < 7; i++)
    cv.fillRect(0, i * 12, W, 12, rgb(70 + i * 25, 140 + i * 15, 235 - i * 4));
  cv.fillRect(0, 84, W, H - 84, rgb(215, 180, 115));
  int sun = (int)fmodf(180 - bgX * .15f + 9600, 320) - 40;
  cv.fillCircle(sun, 17, 10, rgb(255, 240, 160));
  for (int layer = 0; layer < 2; layer++) {
    float shift = bgX * (layer ? .6f : .3f);
    uint16_t c = layer ? rgb(150, 100, 95) : rgb(165, 140, 170);
    for (int x = 0; x < W; x += 4) {
      float u = (x + shift) * (layer ? .041f : .023f) + layer * 2;
      int h = (int)((layer ? 11 : 22) + (layer ? 6 : 10) * sinf(u) + 5 * sinf(u * 2.7f + 1));
      cv.fillRect(x, HOR + 6 - h, 4, h + 4, c);
    }
  }
}

void drawScene() {
  float camD = pDist - BACK;
  int base = segAt(camD);
  float frac = camD / SEGL - floorf(camD / SEGL);
  float camY = roadY(pDist) + CAMH + py * .65f;
  float camX = px * .85f;
  int sx = 0, sy = 0;
  if (shake > 0) { sx = (int)random(-3, 4); sy = (int)random(-2, 3); }

  float x = 0, dx = -trC[base] * frac;
  float cx[DRAW + 2], cy[DRAW + 2];
  for (int k = 0; k <= DRAW + 1; k++) {                    // положение стыков отрезков
    int i = (base + k) % SEGS;
    cx[k] = x; cy[k] = trY[i];
    x += dx; dx += trC[i];
  }
  for (int k = 0; k <= DRAW; k++) {
    float z = (k - frac) * SEGL, X = cx[k], Y = cy[k];
    if (z < 1.6f) {                                         // обрезка у камеры
      float t = clampf((1.6f - z) / SEGL, 0, 1);
      X += (cx[k + 1] - cx[k]) * t; Y += (cy[k + 1] - cy[k]) * t; z = 1.6f;
    }
    float s = FOC / z;
    scr[k] = {W / 2 + sx + (X - camX) * s, HOR + sy - (Y - camY) * s, s};
  }

  // вход в ближайший туннель: всё, что внутри, видно только через проём
  int portal = -1;
  if (!(trF[base] & F_TUN))
    for (int k = 1; k < DRAW; k++)
      if (trF[(base + k) % SEGS] & F_TUN) { portal = k; break; }
  int px0 = 0, py0 = 0, px1 = W, py1 = H;
  if (portal > 0) {
    const Scr &a = scr[portal];
    px0 = (int)clampf(a.x - WALL * a.s, 0, W); px1 = (int)clampf(a.x + WALL * a.s, 0, W);
    py0 = (int)clampf(a.y - 5.5f * a.s, 0, H); py1 = H;
  }

  for (int k = DRAW - 1; k >= 0; k--) {
    int i = (base + k) % SEGS;
    const Scr &n = scr[k], &f = scr[k + 1];
    bool tun = trF[i] & F_TUN;
    bool clipped = portal > 0 && k >= portal && tun;
    if (clipped) cv.setClipRect(px0, py0, px1 - px0, py1 - py0);
    bool alt = (i / 3) & 1;
    int yn = (int)clampf(n.y, -300, 400), yf = (int)clampf(f.y, -300, 400);
    if (yn > yf) {                                          // полоса земли и дороги
      int from = yf < 0 ? 0 : yf, to = yn > H ? H : yn;
      for (int y = from; y < to; y++) {
        float t = (y + .5f - f.y) / (n.y - f.y);
        t = clampf(t, 0, 1);
        float c = f.x + (n.x - f.x) * t, s = f.s + (n.s - f.s) * t;
        uint16_t ground = tun ? (alt ? rgb(95, 85, 80) : rgb(80, 72, 68)) : (alt ? rgb(222, 185, 112) : rgb(208, 170, 100));
        cv.drawFastHLine(0, y, W, ground);
        int hw = (int)(RW * s), mid = (int)c, rum = hw / 9 + 1;
        cv.drawFastHLine(mid - hw - rum, y, 2 * (hw + rum), alt ? rgb(225, 35, 30) : rgb(240, 240, 240));
        uint16_t road = tun ? (alt ? rgb(62, 62, 68) : rgb(56, 56, 62)) : (alt ? rgb(104, 104, 110) : rgb(96, 96, 102));
        cv.drawFastHLine(mid - hw, y, 2 * hw, road);
        if (i == 1 && hw > 4)                                  // финиш в клетку
          for (int m = 0; m < 10; m++)
            cv.drawFastHLine(mid - hw + m * hw / 5, y, hw / 5 + 1,
                             ((m + (t > .5f)) & 1) ? rgb(240, 240, 240) : rgb(25, 25, 25));
        int lw = hw / 40 + 1;
        if (alt && i != 1) {
          cv.drawFastHLine(mid - hw / 3 - lw / 2, y, lw, rgb(235, 235, 235));
          cv.drawFastHLine(mid + hw / 3 - lw / 2, y, lw, rgb(235, 235, 235));
        }
      }
    }
    if (trF[i] & F_RAMP) {                                  // трамплин
      float lift = 1.1f * f.s;
      quad((int)(n.x - 4.2f * n.s), yn, (int)(n.x + 4.2f * n.s), yn,
           (int)(f.x + 4.2f * f.s), (int)(f.y - lift), (int)(f.x - 4.2f * f.s), (int)(f.y - lift), rgb(250, 190, 20));
      for (int m = -2; m <= 2; m += 2)
        quad((int)(n.x + (m - .5f) * n.s), yn, (int)(n.x + (m + .5f) * n.s), yn,
             (int)(f.x + (m + .5f) * f.s), (int)(f.y - lift), (int)(f.x + (m - .5f) * f.s), (int)(f.y - lift), rgb(35, 35, 35));
    }
    if (tun && (k < 24 || i % 4 == 0)) {                    // стены и потолок
      int l = (int)clampf(f.x - WALL * f.s, -1, W), r = (int)clampf(f.x + WALL * f.s, 0, W + 1);
      int top = (int)clampf(f.y - 5.5f * f.s, -1, H), bot = (int)clampf(f.y, 0, H);
      uint16_t wall = alt ? rgb(110, 96, 88) : rgb(86, 76, 72);
      if (top > 0) cv.fillRect(0, 0, W, top, shade(wall, .7f));
      if (bot > top) {
        if (l > 0) cv.fillRect(0, top, l, bot - top, wall);
        if (r < W) cv.fillRect(r, top, W - r, bot - top, wall);
      }
      // боковые грани ближней части отрезка
      quad((int)clampf(n.x - WALL * n.s, -500, 700), yn, l, bot, l, top,
           (int)clampf(n.x - WALL * n.s, -500, 700), (int)clampf(n.y - 5.5f * n.s, -300, 400), wall);
      quad((int)clampf(n.x + WALL * n.s, -500, 700), yn, r, bot, r, top,
           (int)clampf(n.x + WALL * n.s, -500, 700), (int)clampf(n.y - 5.5f * n.s, -300, 400), wall);
      if (i % 6 == 0 && f.y - 5.5f * f.s >= 0) {             // лампы
        int lw = (int)(2.0f * f.s) + 1, lh = (int)(.3f * f.s) + 1;
        cv.fillRect((int)f.x - lw / 2, top, lw, lh, rgb(255, 235, 150));
        cv.fillRect(l, (int)(f.y - 3.0f * f.s), (int)(.25f * f.s) + 1, lh, rgb(255, 170, 60));
        cv.fillRect(r - (int)(.25f * f.s) - 1, (int)(f.y - 3.0f * f.s), (int)(.25f * f.s) + 1, lh, rgb(255, 170, 60));
      }
    }
    if (clipped) cv.clearClipRect();
    if (portal == k) {                                      // скала с въездом
      int l = (int)clampf(n.x - WALL * n.s, 0, W), r = (int)clampf(n.x + WALL * n.s, 0, W);
      int top = (int)clampf(n.y - 5.5f * n.s, 0, H), peak = (int)clampf(n.y - 12.0f * n.s, 0, H);
      int bot = (int)clampf(n.y, 0, H);
      uint16_t rock = rgb(140, 95, 70);
      if (top > peak) cv.fillRect(0, peak, W, top - peak, rock);
      if (bot > top) { cv.fillRect(0, top, l, bot - top, rock); cv.fillRect(r, top, W - r, bot - top, rock); }
      for (int m = 0; m < 8; m++) {
        int bx = m * 32, bh = (int)((1.0f + (m * 5 % 4)) * n.s);
        cv.fillTriangle(bx - 8, peak, bx + 16, peak - bh, bx + 40, peak, rock);
      }
      cv.drawRect(l - 1, top - 1, r - l + 2, bot - top + 2, rgb(250, 210, 40));
    }
    if (!tun) {                                             // отбойники
      for (int side = -1; side <= 1; side += 2) {
        if (!(trF[i] & (side < 0 ? F_RAILL : F_RAILR))) continue;
        int xn = (int)clampf(n.x + side * RAIL * n.s, -500, 700), xf = (int)clampf(f.x + side * RAIL * f.s, -500, 700);
        quad(xn, (int)(n.y - 1.05f * n.s), xf, (int)(f.y - 1.05f * f.s), xf, (int)(f.y - .5f * f.s), xn, (int)(n.y - .5f * n.s),
             alt ? rgb(215, 220, 230) : rgb(160, 168, 185));
        if (i % 2 == 0) cv.fillRect(xn - (int)(.1f * n.s), (int)(n.y - .9f * n.s), (int)(.2f * n.s) + 1, (int)(.9f * n.s) + 1, rgb(90, 90, 100));
      }
      if (i % 6 == 0 && k < 60) {
        for (int side = -1; side <= 1; side += 2) {
          if ((i * 13 + side + 20) % 5 == 0) continue;
          float off = side * (12.0f + (i * 11 + side + 40) % 7);
          drawProp(i, n.x + off * n.s, n.y, n.s, side);
        }
      }
    }
    // машины, обломки и дым на этом отрезке
    if (portal > 0 && k > portal && tun) cv.setClipRect(px0, py0, px1 - px0, py1 - py0);
    float lo = k * SEGL - frac * SEGL, hi = lo + SEGL;     // расстояние от камеры
    auto place3 = [&](float d, float lx, float &ox, float &oy, float &s) -> bool {
      float z = relDist(d) + BACK;
      if (z < lo || z >= hi || z < 3.0f) return false;
      float t = (z - lo) / SEGL;
      s = FOC / z;
      float X = cx[k] + (cx[k + 1] - cx[k]) * t, Y = cy[k] + (cy[k + 1] - cy[k]) * t;
      ox = W / 2 + sx + (X + lx - camX) * s;
      oy = HOR + sy - (Y - camY) * s;
      return true;
    };
    float ox, oy, s;
    for (int j = 0; j < NCAR; j++) {
      Car &c = car[j];
      if (c.mode == WRECK || !place3(c.dist, c.x, ox, oy, s)) continue;
      cv.fillEllipse((int)ox, (int)oy, (int)(1.2f * s), (int)(.18f * s), rgb(40, 38, 40));
      float a = c.mode == SWERVE ? .16f * sinf(clockT * 22) : clampf(c.vx * .025f, -.3f, .3f);
      drawCar(ox, oy - c.y * s, s, c.col, a, clampf((c.tx - c.x) * .04f, -.18f, .18f), c.mode == SWERVE, false, true);
    }
    for (int j = 0; j < NJUNK; j++) {
      Junk &q = junk[j];
      if (q.type != J_NONE && place3(q.dist, q.x, ox, oy, s)) drawJunk(q, ox, oy - q.y * s, s);
    }
    if (state != DEAD && state != OVER && state != TITLE && place3(pDist, px, ox, oy, s)) {
      cv.fillEllipse((int)ox, (int)oy, (int)(1.25f * s), (int)(.18f * s), rgb(35, 33, 35));
      if (safeT <= 0 || ((int)(clockT * 12) & 1))
        drawCar(ox, oy - py * s, s, rgb(230, 30, 30), steer * .06f + clampf(pvx * .012f, -.15f, .15f),
                steer * .2f, braking, boosting, true);
    }
    for (int j = 0; j < NPART; j++) {
      Part &p = part[j];
      if (p.life > 0 && place3(p.dist, p.x, ox, oy, s)) drawPart(p, ox, oy, s);
    }
    if (portal > 0 && k > portal && tun) cv.clearClipRect();
  }
}

void text(int x, int y, const char *s, uint16_t c, int size) {
  cv.setTextSize(size);
  cv.setTextColor(rgb(0, 0, 0)); cv.setCursor(x + 1, y + 1); cv.print(s);
  cv.setTextColor(c); cv.setCursor(x, y); cv.print(s);
  cv.setTextSize(1);
}
void drawHud() {
  char b[32];
  uint16_t white = rgb(255, 255, 255), yellow = rgb(255, 220, 50);
  cv.fillRect(2, 2, 62, 26, rgb(15, 15, 25));
  snprintf(b, sizeof(b), "%3d", (int)(pv * 3.6f)); text(5, 5, b, boosting ? rgb(90, 220, 255) : white, 2);
  text(43, 12, "kmh", yellow, 1);
  cv.fillRect(5, 23, 56, 3, rgb(60, 60, 70));
  cv.fillRect(5, 23, (int)(56 * nitro), 3, rgb(60, 200, 255));
  cv.fillRect(178, 2, 60, 26, rgb(15, 15, 25));
  snprintf(b, sizeof(b), "POS %d/%d", place, NCAR + 1); text(182, 5, b, yellow, 1);
  int lap = clampi((int)(pDist / TRACK_LEN) + 1, 1, LAPS);
  snprintf(b, sizeof(b), "LAP %d/%d", lap, LAPS); text(182, 17, b, white, 1);
  for (int i = 0; i < lives; i++) {
    cv.fillRect(70 + i * 12, 4, 9, 5, rgb(230, 30, 30));
    cv.fillRect(72 + i * 12, 2, 5, 2, rgb(150, 210, 240));
  }
  cv.fillRect(70, 12, 101, 3, rgb(15, 15, 25));            // полоса круга: где соперники
  for (int i = 0; i <= NCAR; i++) {
    float d = fmodf(i < NCAR ? car[i].dist : pDist, TRACK_LEN) / TRACK_LEN;
    if (d < 0) d += 1;
    cv.fillRect(70 + (int)(d * 98), i < NCAR ? 12 : 11, 3, i < NCAR ? 3 : 6, i < NCAR ? car[i].col : rgb(255, 30, 30));
  }
  if (offroad && state == RACE) text(88, 30, "OFF ROAD!", rgb(255, 120, 30), 1);
}
void panel(int y, int h) {
  cv.fillRect(24, y, 192, h, rgb(15, 15, 30));
  cv.drawRect(24, y, 192, h, rgb(255, 200, 50));
}

void render() {
  drawSky();
  drawScene();
  char b[32];
  uint16_t white = rgb(255, 255, 255), yellow = rgb(255, 220, 50);
  if (state != TITLE) drawHud();
  if (state == TITLE) {
    panel(14, 108);
    text(48, 20, "TURBO CRASH", yellow, 2);
    text(34, 42, ";  gas        .  brake", white, 1);
    text(34, 54, ",  left       /  right", white, 1);
    text(34, 66, "SPACE  nitro", rgb(90, 220, 255), 1);
    text(34, 80, "Ramps, tunnels, 6 rivals", white, 1);
    text(34, 92, "Fast hit = BOOM! 3 lives", rgb(255, 130, 90), 1);
    if ((int)(clockT * 2) & 1) text(81, 108, "PRESS ENTER", yellow, 1);
  } else if (state == COUNT) {
    int left = 3 - (int)stateT;
    snprintf(b, sizeof(b), "%d", clampi(left, 1, 3));
    text(111, 38, b, yellow, 4);
  } else if (state == DEAD && stateT > 2.2f) {
    panel(42, 46);
    text(60, 49, "CRASHED!", rgb(255, 90, 50), 2);
    text(66, 73, lives > 0 ? "ENTER: continue" : "ENTER: next", white, 1);
  } else if (state == OVER) {
    panel(42, 46);
    text(66, 49, "GAME OVER", rgb(255, 90, 50), 2);
    text(66, 73, "ENTER: new race", white, 1);
  } else if (state == FINISH) {
    panel(36, 60);
    snprintf(b, sizeof(b), place == 1 ? "YOU WIN!" : "PLACE %d", place);
    text(72, 44, b, yellow, 2);
    text(66, 76, "ENTER: new race", white, 1);
  }
  if (msgT > 0 && (state == RACE)) {
    int n = 0; while (msg[n]) n++;
    text(120 - n * 6, 40, msg, yellow, 2);
  }
  cv.pushSprite(0, 0);
}

// ---------------- запуск ----------------
void setup() {
  auto cfg = M5.config();
  M5Cardputer.begin(cfg, true);
  M5Cardputer.Display.setRotation(0);       // так экран стоит ровно на вашем устройстве
  if (M5Cardputer.Display.width() < M5Cardputer.Display.height()) M5Cardputer.Display.setRotation(1);
  M5Cardputer.Speaker.setVolume(90);
  cv.setColorDepth(16);
  cv.createSprite(W, H);
  buildTrack();
  newRace();
  state = TITLE;
  last = millis();
}

void loop() {
  M5Cardputer.update();
  uint32_t now = millis();
  float dt = (now - last) / 1000.0f;
  if (dt < 0.033f) { delay(2); return; }
  if (dt > 0.08f) dt = 0.08f;
  last = now;
  auto &kb = M5Cardputer.Keyboard;
  auto &ks = kb.keysState();
  bool enter = ks.enter, press = enter && !wasEnter;
  wasEnter = enter;
  if (press) {
    if (state == TITLE || state == OVER || (state == FINISH && stateT > 1.5f)) { newRace(); state = COUNT; stateT = 0; }
    else if (state == DEAD && stateT > 2.2f) {
      if (lives > 0) respawn(); else { state = OVER; stateT = 0; }
    }
  }
  update(dt, kb.isKeyPressed(';'), kb.isKeyPressed('.'),
         kb.isKeyPressed(',') || kb.isKeyPressed('l'),
         kb.isKeyPressed('/') || kb.isKeyPressed('\''), ks.space);
  render();
}
