#include <Arduino.h>
#include "pins.h"
#include "green_time.h"
#include "phases.h"
#include "trafficflow.h"

// ============================================================================
//  green_time.cpp  ·  任务三：动态配时算法                【甲 负责】
// ----------------------------------------------------------------------------
//  本文件只有 1 处 TODO，但它是整个作品"有没有算法含量"的分水岭。
// ============================================================================

// ============================================================================
//  ★★★ TODO（任务三 · 第 4 处）：分段映射 ★★★
// ============================================================================
//  目标：把排队长度换成绿灯时长。用指导文档 §1.5.4 那张表：
//
//      排队长度        车流判定     该方向绿灯时长
//      > 60 cm         通畅         4 秒  (GREEN_MIN)
//      30 ~ 60 cm      一般         8 秒  (GREEN_BASE)
//      10 ~ 30 cm      拥挤        14 秒
//      < 10 cm         严重拥堵    20 秒  (GREEN_MAX)
//
//  三条硬要求（每一条答辩都可能被问）：
//
//    1) queueCm < 0（测距失败）时返回 GREEN_BASE。
//       不能让一次测距失败把绿灯时长算成 0 —— 那等于让这个方向永远红灯。
//
//    2) 结果必须夹在 [GREEN_MIN, GREEN_MAX] 之间。
//       没有下限 → 某个方向一直拿不到绿灯，术语叫"饥饿"；
//       没有上限 → 另一个方向会等到崩溃。
//       注意：map() 不会帮你夹边界，得自己写 min/max 或 if 判断。
//
//    3) 边界值自己定清楚，并写进报告。
//       比如 10cm 到底算"拥挤"还是"严重拥堵"？你定了就是你的设计决策，
//       但要在报告里把理由写出来（阈值是怎么取的、有没有实测支撑）。
//
//  提示：直接用 if / else if 写分段是最清楚的，
//        比 map() 更好读，也更容易解释给老师听。
// ============================================================================
unsigned long calcGreenTime(float queueCm) {
  // 测距失败（-1）：退回基准值。
  // 绝不能让失败被当成"0 厘米"——那会被判成严重拥堵，这个方向就一直霸占
  // 绿灯，另一个方向直接饿死。
  if (queueCm < 0.0f) return GREEN_BASE;

  // 阈值来自指导文档 §1.5.4：车越近越堵，绿灯越长。
  // 单位是毫秒！14000 才是 14 秒，写成 GREEN_BASE+6 只有 8006ms（8 秒），
  // 会和"一般"档完全分不开 —— 这是本文件最容易犯的错。
  if (queueCm < 10.0f)  return GREEN_MAX;   // 严重拥堵 → 20 秒
  if (queueCm <= 30.0f) return 14000UL;     // 拥挤     → 14 秒
  if (queueCm <= 60.0f) return GREEN_BASE;  // 一般     →  8 秒
  return GREEN_MIN;                         // 通畅     →  4 秒（也是兜底分支）
}

// ============================================================================
//  已实现：粘合逻辑（不用改）
// ----------------------------------------------------------------------------
//  为什么要在"相位刚变化"时才写入？
//  因为绿灯时长一旦开始跑就不该中途被改 —— 否则倒计时会来回跳，
//  而且"这个方向到底放多久"会变得无法解释。
// ============================================================================
// 超声波只装在**南北向**路口（见指导文档 §1.6.2 接线表：TRIG=D10 / ECHO=D11）。
// 所以只有南北**直行**绿灯能拿到车流数据。东西向没有传感器，
// 拿南北向的排队长度去给东西向配时是错的 —— 那等于用别人的车流决定你的灯。
// 左转绿灯也不参与动态配时：左转车流远小于直行，固定 T_LEFT_GREEN 即可。
// ⚠ 如果实物上装反了，只改这一行。
static const Phase kSensorPhase = PHASE_NS_STRAIGHT_GREEN;

void greenTimeUpdate() {
  static Phase lastPhase = PHASE_ALL_RED_4;   // 初值故意和起始相位不同，保证开机第一次也会写入

  Phase p = phasesCurrent();
  if (p == lastPhase) return;               // 相位没变 → 什么都不做
  lastPhase = p;

  // 只处理「直行绿灯」。左转绿是固定时长，不参与动态配时。
  if (p != PHASE_NS_STRAIGHT_GREEN && p != PHASE_EW_STRAIGHT_GREEN) return;

  unsigned long ms;
  if (p == kSensorPhase) {
    // 这一侧有传感器：按排队长度动态配时
    float cm = trafficflowQueueCm();
    ms = calcGreenTime(cm);
    phasesSetDuration(ms);

    Serial.print(F("[green] "));
    Serial.print(phasesName(p));
    Serial.print(F(" queue="));
    Serial.print(cm, 1);
    Serial.print(F("cm -> "));
    Serial.print(ms);
    Serial.println(F("ms (dynamic)"));
  } else {
    // 另一侧没有传感器：固定基准值，不猜。
    // 这也是"宁可保守也不要瞎猜"的具体体现 —— 报告里要写清这个取舍。
    ms = GREEN_BASE;
    phasesSetDuration(ms);

    Serial.print(F("[green] "));
    Serial.print(phasesName(p));
    Serial.print(F(" fixed "));
    Serial.print(ms);
    Serial.println(F("ms (no sensor)"));
  }
}
