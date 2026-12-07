#include <Arduino.h>
#include "pins.h"
#include "phases.h"

// ============================================================================
//  phases.cpp  ·  任务一：四相位状态机与灯输出        【甲 负责】
// ----------------------------------------------------------------------------
//  除 phasesUpdate() 外，本文件其余部分都已写好（属于基础设施，不用改）。
// ============================================================================

// --- 硬件映射 --------------------------------------------------------------
// 下面这张表的下标顺序，和这里 6 个引脚的顺序必须一一对应：
//   0=南北红  1=南北黄  2=南北绿  3=东西红  4=东西黄  5=东西绿
static const uint8_t kLights[6] = {
  PIN_NS_R, PIN_NS_Y, PIN_NS_G,
  PIN_EW_R, PIN_EW_Y, PIN_EW_G
};

// --- 查表法：每个相位下六个灯的亮灭 -----------------------------------------
//  行 = 相位（顺序与 enum Phase 完全一致）
//  列 = 上面 kLights 的 6 个灯，1=亮 0=灭
//
//  用查表法而不是手写六行 digitalWrite 的原因：手写一定会漏掉某一颗灯，
//  而"漏掉一颗红灯"的直接后果就是两个方向同时绿灯 —— 那是本题最严重的逻辑错误。
//  查表法从根上杜绝了这件事：每一行都必须写满 6 个数。
static const uint8_t kTable[PHASE_COUNT][6] = {
  /* NS_STRAIGHT_GREEN  */ { 0, 0, 1,   1, 0, 0 },  // 南北绿，东西红
  /* NS_STRAIGHT_YELLOW */ { 0, 1, 0,   1, 0, 0 },  // 南北黄，东西红
  /* ALL_RED_1          */ { 1, 0, 0,   1, 0, 0 },  // 全红
  /* NS_LEFT_GREEN      */ { 0, 0, 1,   1, 0, 0 },  // 南北绿 ← 左转复用直行的灯
  /* NS_LEFT_YELLOW     */ { 0, 1, 0,   1, 0, 0 },  // 南北黄 ← 同上
  /* ALL_RED_2          */ { 1, 0, 0,   1, 0, 0 },  // 全红
  /* EW_STRAIGHT_GREEN  */ { 1, 0, 0,   0, 0, 1 },  // 南北红，东西绿
  /* EW_STRAIGHT_YELLOW */ { 1, 0, 0,   0, 1, 0 },  // 南北红，东西黄
  /* ALL_RED_3          */ { 1, 0, 0,   1, 0, 0 },  // 全红
  /* EW_LEFT_GREEN      */ { 1, 0, 0,   0, 0, 1 },  // 东西绿 ← 左转复用直行的灯
  /* EW_LEFT_YELLOW     */ { 1, 0, 0,   0, 1, 0 },  // 东西黄 ← 同上
  /* ALL_RED_4          */ { 1, 0, 0,   1, 0, 0 }   // 全红（也是紧急/行人的插入点）
};

//  说明：硬件只有 6 个灯，所以「NS_LEFT_GREEN」和「NS_STRAIGHT_GREEN」在灯上
//  完全一样（都是南北绿）。这两个相位靠内部状态和串口日志区分。
//  如果以后换成 74HC595 扩展出 44 个灯，只需要改这张表和 kLights，迁移逻辑不用动。
static const char* const kNames[PHASE_COUNT] = {
  "NS_STRAIGHT_GREEN", "NS_STRAIGHT_YELLOW", "ALL_RED_1",
  "NS_LEFT_GREEN",     "NS_LEFT_YELLOW",     "ALL_RED_2",
  "EW_STRAIGHT_GREEN", "EW_STRAIGHT_YELLOW", "ALL_RED_3",
  "EW_LEFT_GREEN",     "EW_LEFT_YELLOW",     "ALL_RED_4"
};

// --- 内部状态 --------------------------------------------------------------
static Phase         g_phase = PHASE_NS_STRAIGHT_GREEN;
static unsigned long g_start = 0;              // 本相位开始的时刻
static unsigned long g_dur   = GREEN_BASE;     // 本相位的总时长

// ============================================================================
//  已实现：生命周期与输出
// ============================================================================

void phasesInit() {
  for (uint8_t i = 0; i < 6; i++) {
    pinMode(kLights[i], OUTPUT);
    digitalWrite(kLights[i], LOW);
  }
  g_phase = PHASE_NS_STRAIGHT_GREEN;
  g_dur   = GREEN_BASE;
  g_start = millis();
  phasesApplyLights();
}

void phasesApplyLights() {
  const uint8_t* row = kTable[(uint8_t)g_phase];
  for (uint8_t i = 0; i < 6; i++) {
    digitalWrite(kLights[i], row[i] ? HIGH : LOW);
  }
}

void phasesSelfTest() {
  Serial.println(F("[selftest] lighting 6 LEDs in order: NS R/Y/G -> EW R/Y/G"));
  for (uint8_t i = 0; i < 6; i++) {
    digitalWrite(kLights[i], HIGH);
    // 这里用 delay() 是允许的：它只在开机时跑一次，不参与任何循环计时。
    // ★ 但在 loop() 里、以及任何任务的计时逻辑里，delay() 都是禁止的。★
    delay(500);
    digitalWrite(kLights[i], LOW);
  }
  Serial.println(F("[selftest] done. LED dark or wrong order? check wiring first"));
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
    case PHASE_EW_LEFT_YELLOW:     g_dur = T_YELLOW;     break;
    default:                       g_dur = T_ALL_RED;    break;  // 四个全红
  }

  phasesApplyLights();                       // ④ 立刻刷新灯

  // --- 第 3 步：日志，答辩演示时一眼能看出状态在动 ---
  //  ⚠ 灯只有 6 个，直行和左转在灯上长得一样，只有这行日志能区分它们。
  Serial.print('['); Serial.print(now); Serial.print(F("] "));
  Serial.println(phasesName(g_phase));
}
