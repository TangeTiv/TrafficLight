#include <Arduino.h>
#include <string.h>
#include "pins.h"
#include "phases.h"

// ============================================================================
//  phases.cpp  ·  任务一：四相位状态机与灯输出        【甲 负责】
// ----------------------------------------------------------------------------
//  本文件分两层：
//    输出层   相位 → 48 位帧 → 6 片 74HC595          （基础设施，见下面 §输出层）
//    状态机   12 个相位之间的迁移                     （任务一）
//
//  两层之间只有一个接触面：phasesApplyLights()。
//  以后要改灯的排布，只动输出层；要改时序，只动状态机。互不影响。
// ============================================================================

// ============================================================================
//  输出层：位序与帧
// ============================================================================
//  6 片 595 串成一条 48 位的移位寄存器，全局位号 n 落在第 n/8 片的 Q(n%8) 上，
//  位 44..47 空置。
//
//  44 盏灯按 4 个路口方向分组，每组 11 盏，组内顺序固定：
//      0 直行绿   1 直行黄   2 直行红
//      3 左转绿   4 左转黄   5 左转红
//      6 右转绿   7 右转黄   8 右转红
//      9 行人绿  10 行人红
//  组 0=北  组 1=南  组 2=东  组 3=西（南北同步、东西同步）
//
//  ⚠ 组内顺序一旦定了就不能改：改一位，全部灯的对应关系一起错位，
//    而现象往往只是"某盏黄灯变成了绿灯"——从现象几乎反推不出原因。
enum Lamp : uint8_t {
  LAMP_STRAIGHT_G = 0, LAMP_STRAIGHT_Y, LAMP_STRAIGHT_R,
  LAMP_LEFT_G,         LAMP_LEFT_Y,     LAMP_LEFT_R,
  LAMP_RIGHT_G,        LAMP_RIGHT_Y,    LAMP_RIGHT_R,
  LAMP_PED_G,          LAMP_PED_R
};

enum Group : uint8_t { GRP_N = 0, GRP_S, GRP_E, GRP_W };

static inline uint8_t lampBit(uint8_t group, uint8_t lamp) {
  return (uint8_t)(group * LAMPS_PER_GROUP + lamp);
}

// 往帧里写一位。n 越界直接忽略，避免将来改排布时越界写内存。
static inline void putBit(uint8_t* f, uint8_t n, bool on) {
  if (n >= SR_CHIPS * 8) return;
  if (on) f[n >> 3] |=  (uint8_t)(1u << (n & 7));
  else    f[n >> 3] &= (uint8_t)~(1u << (n & 7));
}

// 把 48 位推到链上。
//   ⚠ 字节顺序是这里唯一的坑：先进芯片的位会被后面的位一路推到链尾，
//     所以【先发第 5 片、最后发第 0 片】。写反了整条链错 40 位，
//     现象是"灯全乱"，而且很难看出和字节顺序有关。
static void shiftOutFrame(const uint8_t* f) {
  digitalWrite(PIN_SR_STCP, LOW);                   // 锁存保持：这期间输出不变
  for (int8_t i = SR_CHIPS - 1; i >= 0; i--) {
    shiftOut(PIN_SR_DS, PIN_SR_SHCP, MSBFIRST, f[i]);
  }
  digitalWrite(PIN_SR_STCP, HIGH);                  // 上升沿：48 位同时出现在 Q0..Q7
}

// --- 单个方向的四种"放行" ------------------------------------------------
//  进来时该方向四盏红灯已经点亮（见 phasesApplyLights 的第 ① 步），
//  这里负责"关掉挡住这盏绿灯的红灯，再点亮该亮的灯"。

static void straightGreen(uint8_t* f, uint8_t g) {
  putBit(f, lampBit(g, LAMP_STRAIGHT_R), false);
  putBit(f, lampBit(g, LAMP_STRAIGHT_G), true);
  // 规则：右转箭头全程跟随直行（直行绿 → 右转绿，直行黄 → 右转黄）
  putBit(f, lampBit(g, LAMP_RIGHT_R), false);
  putBit(f, lampBit(g, LAMP_RIGHT_G), true);
  // 规则：行人灯跟随同方向直行相位放行
  putBit(f, lampBit(g, LAMP_PED_R), false);
  putBit(f, lampBit(g, LAMP_PED_G), true);
}

static void straightYellow(uint8_t* f, uint8_t g, bool pedOn) {
  putBit(f, lampBit(g, LAMP_STRAIGHT_R), false);
  putBit(f, lampBit(g, LAMP_STRAIGHT_Y), true);
  putBit(f, lampBit(g, LAMP_RIGHT_R), false);
  putBit(f, lampBit(g, LAMP_RIGHT_Y), true);
  // 黄灯期间行人灯"绿闪"：亮的一半由 pedOn 决定，暗的一半两盏都不亮。
  // 不用"绿红交替"——那看起来像故障，不像闪烁。
  putBit(f, lampBit(g, LAMP_PED_R), false);
  putBit(f, lampBit(g, LAMP_PED_G), pedOn);
}

static void leftGreen(uint8_t* f, uint8_t g) {
  putBit(f, lampBit(g, LAMP_LEFT_R), false);
  putBit(f, lampBit(g, LAMP_LEFT_G), true);
  // 左转期间直行、右转、行人全部保持红灯（规则：第 4 步）
}

static void leftYellow(uint8_t* f, uint8_t g) {
  putBit(f, lampBit(g, LAMP_LEFT_R), false);
  putBit(f, lampBit(g, LAMP_LEFT_Y), true);
}

// --- 查表法的替代品：由相位算出整帧 ---------------------------------------
//  12 个相位 × 44 盏灯的显式表格是 528 个数，既写不对也看不出错。
//  改成"先全红、再按相位放开对应方向"——每行规则只有一句，读一眼就能核对。
//  安全性由第 ① 步保证：任何相位下四个方向都先被置红，不可能出现双绿。
static const char* const kNames[PHASE_COUNT] = {
  "NS_STRAIGHT_GREEN", "NS_STRAIGHT_YELLOW", "ALL_RED_1",
  "NS_LEFT_GREEN",     "NS_LEFT_YELLOW",     "ALL_RED_2",
  "EW_STRAIGHT_GREEN", "EW_STRAIGHT_YELLOW", "ALL_RED_3",
  "EW_LEFT_GREEN",     "EW_LEFT_YELLOW",     "ALL_RED_4"
};

// --- 内部状态 --------------------------------------------------------------
static Phase         g_phase   = PHASE_NS_STRAIGHT_GREEN;
static unsigned long g_start   = 0;            // 本相位开始的时刻
static unsigned long g_dur     = GREEN_BASE;   // 本相位的总时长
static bool          g_pedOn   = true;         // 行人绿闪：当前这一拍亮不亮
static unsigned long g_lastFlash = 0;          // 上次翻转的时刻

// 只有"直行黄灯"这两个相位需要行人绿闪；左转黄灯时行人本来就是红的。
static bool isStraightYellow(Phase p) {
  return p == PHASE_NS_STRAIGHT_YELLOW || p == PHASE_EW_STRAIGHT_YELLOW;
}

// ============================================================================
//  已实现：生命周期与输出
// ============================================================================

void phasesInit() {
  pinMode(PIN_SR_DS,   OUTPUT);
  pinMode(PIN_SR_SHCP, OUTPUT);
  pinMode(PIN_SR_STCP, OUTPUT);
  digitalWrite(PIN_SR_STCP, LOW);
  digitalWrite(PIN_SR_DS,   LOW);
  digitalWrite(PIN_SR_SHCP, LOW);

  // 上电先推 48 个 0，把移位寄存器里可能残留的随机电平清掉。
  // 不清的后果：开机瞬间会有几盏灯乱亮，看起来像"初始化没做"。
  for (uint8_t i = 0; i < SR_CHIPS; i++) {
    shiftOut(PIN_SR_DS, PIN_SR_SHCP, MSBFIRST, 0x00);
  }
  digitalWrite(PIN_SR_STCP, HIGH);

  g_phase     = PHASE_NS_STRAIGHT_GREEN;
  g_dur       = GREEN_BASE;
  g_start     = millis();
  g_pedOn     = true;
  g_lastFlash = g_start;
  phasesApplyLights();
}

void phasesApplyLights() {
  uint8_t f[SR_CHIPS];
  memset(f, 0, sizeof(f));

  // ① 四个方向先全部置红：直行红 / 左转红 / 右转红 / 行人红
  for (uint8_t g = 0; g < LAMP_GROUPS; g++) {
    putBit(f, lampBit(g, LAMP_STRAIGHT_R), true);
    putBit(f, lampBit(g, LAMP_LEFT_R),     true);
    putBit(f, lampBit(g, LAMP_RIGHT_R),    true);
    putBit(f, lampBit(g, LAMP_PED_R),      true);
  }

  // ② 再按当前相位放开对应方向
  switch (g_phase) {
    case PHASE_NS_STRAIGHT_GREEN:
      straightGreen(f, GRP_N); straightGreen(f, GRP_S); break;
    case PHASE_NS_STRAIGHT_YELLOW:
      straightYellow(f, GRP_N, g_pedOn);
      straightYellow(f, GRP_S, g_pedOn); break;
    case PHASE_NS_LEFT_GREEN:
      leftGreen(f, GRP_N); leftGreen(f, GRP_S); break;
    case PHASE_NS_LEFT_YELLOW:
      leftYellow(f, GRP_N); leftYellow(f, GRP_S); break;
    case PHASE_EW_STRAIGHT_GREEN:
      straightGreen(f, GRP_E); straightGreen(f, GRP_W); break;
    case PHASE_EW_STRAIGHT_YELLOW:
      straightYellow(f, GRP_E, g_pedOn);
      straightYellow(f, GRP_W, g_pedOn); break;
    case PHASE_EW_LEFT_GREEN:
      leftGreen(f, GRP_E); leftGreen(f, GRP_W); break;
    case PHASE_EW_LEFT_YELLOW:
      leftYellow(f, GRP_E); leftYellow(f, GRP_W); break;
    default:
      break;   // 四个 ALL_RED：保持第 ① 步的全红
  }

  shiftOutFrame(f);
}

void phasesSelfTest() {
  // 逐盏点亮，用来判断"是哪一盏灯/哪个电阻接错了"。
  // 灯全乱时先看这个：如果连自检的顺序都不对，问题在接线或位序，
  // 不在状态机。
  Serial.println(F("[selftest] sweeping 44 lamps: N,S,E,W  x  SG SY SR LG LY LR RG RY RR PG PR"));
  uint8_t f[SR_CHIPS];
  for (uint8_t g = 0; g < LAMP_GROUPS; g++) {
    for (uint8_t l = 0; l < LAMPS_PER_GROUP; l++) {
      memset(f, 0, sizeof(f));
      putBit(f, lampBit(g, l), true);
      shiftOutFrame(f);
      // 这里用 delay() 是允许的：它只在开机时跑一次，不参与任何循环计时。
      // ★ 但在 loop() 里、以及任何任务的计时逻辑里，delay() 都是禁止的。★
      delay(60);
    }
  }
  Serial.println(F("[selftest] done. a dark step = that lamp or its resistor is mis-wired"));
  phasesApplyLights();
}

// ============================================================================
//  已实现：状态查询与控制
// ============================================================================

Phase phasesCurrent() {
  return g_phase;
}

unsigned long phasesStartMillis() {
  return g_start;
}

unsigned long phasesDuration() {
  return g_dur;
}

unsigned long phasesRemainMs(unsigned long now) {
  unsigned long elapsed = now - g_start;         // 减法写法，免疫 millis() 溢出
  return (elapsed >= g_dur) ? 0UL : (g_dur - elapsed);
}

void phasesSetDuration(unsigned long ms) {
  if (ms < 100UL) ms = 100UL;                    // 防御：别让时长被算成 0
  g_dur = ms;
}

void phasesGoto(Phase p, unsigned long durMs, unsigned long now) {
  g_phase = p;
  g_dur   = (durMs < 100UL) ? 100UL : durMs;
  g_start = now;
  phasesApplyLights();
}

const char* phasesName(Phase p) {
  uint8_t i = (uint8_t)p;
  return (i < PHASE_COUNT) ? kNames[i] : "?";
}

// ============================================================================
//  ★★★ 任务一：相位迁移 ★★★
// ============================================================================
//  答辩会问到的四个点：
//   1) 计时用减法 now - g_start >= g_dur，免疫 millis() 约 49.7 天的溢出。
//   2) 12 个状态构成一个完整闭环，每个绿灯后都跟「黄灯 3 秒 → 全红 2 秒」：
//          NS 直行绿 → NS 直行黄 → 全红 → NS 左转绿 → NS 左转黄 → 全红
//          → EW 直行绿 → EW 直行黄 → 全红 → EW 左转绿 → EW 左转黄 → 全红
//   3) 因为是纯线性闭环，不需要记忆"全红之后去哪个方向"——
//      这点和早期的 5 状态版本不同，那时的 ALL_RED 是共用状态，必须用
//      g_nextGreen 存方向；现在 4 个全红各自独立，直接往下走即可。
//   4) 迁移时四件事的顺序：g_start → g_phase → g_dur → 刷新灯。
//      写反是经典 bug（表现为灯卡住、或跳变得飞快）。
// ============================================================================
void phasesUpdate(unsigned long now) {
  // --- 行人绿闪 ---
  //  只在直行黄灯的 3 秒里闪，每 T_PED_FLASH 翻转一次（约闪 3 下）。
  //  这一步会重推一帧，但只在翻转的那一轮发生（48 位 ≈ 0.2ms），
  //  不影响任何时序，也不违反"非阻塞"。
  if (isStraightYellow(g_phase) && (now - g_lastFlash >= T_PED_FLASH)) {
    g_lastFlash  = now;
    g_pedOn      = !g_pedOn;
    phasesApplyLights();
  }

  if (now - g_start < g_dur) return;         // 没到点就立刻返回，不阻塞任何人

  // --- 第 1 步：决定下一个相位 ---
  Phase next;
  switch (g_phase) {
    case PHASE_NS_STRAIGHT_GREEN:  next = PHASE_NS_STRAIGHT_YELLOW; break;
    case PHASE_NS_STRAIGHT_YELLOW: next = PHASE_ALL_RED_1;          break;
    case PHASE_ALL_RED_1:          next = PHASE_NS_LEFT_GREEN;      break;
    case PHASE_NS_LEFT_GREEN:      next = PHASE_NS_LEFT_YELLOW;     break;
    case PHASE_NS_LEFT_YELLOW:     next = PHASE_ALL_RED_2;          break;
    case PHASE_ALL_RED_2:          next = PHASE_EW_STRAIGHT_GREEN;  break;
    case PHASE_EW_STRAIGHT_GREEN:  next = PHASE_EW_STRAIGHT_YELLOW; break;
    case PHASE_EW_STRAIGHT_YELLOW: next = PHASE_ALL_RED_3;          break;
    case PHASE_ALL_RED_3:          next = PHASE_EW_LEFT_GREEN;      break;
    case PHASE_EW_LEFT_GREEN:      next = PHASE_EW_LEFT_YELLOW;     break;
    case PHASE_EW_LEFT_YELLOW:     next = PHASE_ALL_RED_4;          break;
    default:                       next = PHASE_NS_STRAIGHT_GREEN;  break;  // ALL_RED_4 + 防御
  }

  // --- 第 2 步：迁移，这四行的顺序不能换 ---
  g_start = now;                             // ① 先重置计时基准
  g_phase = next;                            // ② 再换相位

  switch (g_phase) {                         // ③ 设本相位的时长
    case PHASE_NS_STRAIGHT_GREEN:
    case PHASE_EW_STRAIGHT_GREEN:  g_dur = GREEN_BASE;   break;  // 会被动态配时改写
    case PHASE_NS_LEFT_GREEN:
    case PHASE_EW_LEFT_GREEN:      g_dur = T_LEFT_GREEN; break;  // 左转固定，不参与动态配时
    case PHASE_NS_STRAIGHT_YELLOW:
    case PHASE_NS_LEFT_YELLOW:
    case PHASE_EW_STRAIGHT_YELLOW:
    case PHASE_EW_LEFT_YELLOW:
      g_dur       = T_YELLOW;
      g_pedOn     = true;                    // 进黄灯从"亮"开始闪
      g_lastFlash = now;
      break;
    default:                       g_dur = T_ALL_RED;    break;  // 四个全红
  }

  phasesApplyLights();                       // ④ 立刻刷新灯

  // --- 第 3 步：日志，答辩演示时一眼能看出状态在动 ---
  Serial.print('['); Serial.print(now); Serial.print(F("] "));
  Serial.println(phasesName(g_phase));
}
