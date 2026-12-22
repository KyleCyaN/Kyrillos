#pragma once

namespace ChangeMatch
{
    // 广播换图：向所有玩家广播 type 26 重生广播（flag=1），触发整局换图。
    void Trigger(); // 立即广播一次换图（内部菜单按钮直接调用）
}
