"""只读解析 DC-S1 V2.40 离线包中的 TTL 单拍历史与手动保留的计时。"""

import argparse
import json
from pathlib import Path
from struct import Struct

from tools.s1kv import SLOTS, decode_kv, read, require

LAYOUT = Struct("<4s15I")
HISTORY_HEADER = Struct("<4sHH")
HISTORY_CAPACITY = 12
T_RECORDED, T_SUBMITTED, T_LOST = 1, 32, 64
T_CONVERGED, T_PRIORITY = 16, 128
T_AMBIENT, T_FIRST, T_SECOND = 256, 512, 1024
T_JOINED = 2048  # Set only by the isolated scheduling experiment.
AE_HEADER = Struct("<4sI")
AE_ROW = Struct("<HBB4I9hHHBB")
POSITIONS = ("未标注", "机顶直闪", "机顶跳闪", "离机引闪")
MODES = ("关闭", "仅计时", "快门优先")
ORIGIN = "上次手动暂存并已随配置保存的记录，不一定是最新一拍"
HISTORY_ORIGIN = "自动汇总并已随配置保存的记录"
AE_TIMEOUT = "未确认收敛（按超时处理）"
STAGES = (
    ("press_to_meter", "全按到测光"),
    ("meter_to_last_sample", "测光到末次取样"),
    ("last_sample_to_submit", "末次取样到提交"),
)


def load_latest_kv(folder):
    """返回 (generation, name, modules, warnings)；仅选择 S1KV 整体有效代。"""
    winner, warnings = None, []
    for name in SLOTS:
        path = folder / name
        try:
            if not path.is_symlink() and not path.exists():
                continue
            wire = read(path, 24576)
            generation, modules = decode_kv(wire)
        except (OSError, ValueError) as exc:
            warnings.append(f"{name} 无法读取：{exc}")
            continue
        if winner is None or generation > winner[0]:
            winner = generation, name, modules, wire
        elif generation == winner[0]:
            require(wire == winner[3], "两份配置同代但内容不同，请核对原文件")
    require(winner is not None, "。".join(warnings) or "没有找到离线 A/B 配置")
    return (*winner[:3], warnings)


def elapsed(end, start):
    return (end - start) & 0xffffffff


def unpack(raw, *, origin=ORIGIN):
    require(len(raw) == LAYOUT.size, "TTL1 长度错误：应为 64 字节")
    (magic, seq, flags, position, mode, start, entry, first, last, finish,
     turns, wait1, wait2, _errors, _profile, _observed) = LAYOUT.unpack(raw)
    require(magic == b"TTL1", "TTL1 标识错误")
    require(seq != 0 and flags & T_RECORDED and position < len(POSITIONS)
            and 0 < mode < len(MODES), "TTL1 序号、标志或枚举异常")
    submitted, lost = bool(flags & T_SUBMITTED), bool(flags & T_LOST)
    require(submitted != lost and wait1 + wait2 <= turns, "TTL1 结束标志或调度计数异常")
    first_seen = bool(flags & T_FIRST)
    sampled = bool(flags & (T_FIRST | T_SECOND))
    press_ms = elapsed(entry, start)
    meter_ms = elapsed(last, entry) if sampled else None
    submit_ms = None
    if submitted:
        require(first_seen and flags & T_AMBIENT, "TTL1 提交缺少原厂取样标志")
        submit_ms = elapsed(finish, last)
        # 单段范围与插件 fmt_time 一致。
        require(elapsed(first, entry) <= meter_ms and max(press_ms, meter_ms, submit_ms) < 5000,
                "TTL1 已提交记录的时间戳次序或范围异常")
    converged = bool(flags & T_CONVERGED)
    return dict(
        schema="TTL1", seq=seq, flags=flags, record_origin=origin, latest_shot="UNKNOWN",
        position=POSITIONS[position], position_source="用户标注（非自动检测）", mode=MODES[mode],
        submitted=submitted, first_group_ae="已确认收敛" if converged else AE_TIMEOUT if submitted else "未确认",
        camera_timing_valid=submitted and converged and not bool(flags & (T_JOINED | T_SECOND)),
        uart_pending_polls=_errors >> 16,
        timing_ms=dict(press_to_meter=press_ms, meter_to_last_sample=meter_ms,
                       last_sample_to_submit=submit_ms),
        native_meter_turns=turns, wait1_turns=wait1, wait2_turns=wait2,
        ui_yield_armed=bool(flags & T_PRIORITY), ui_yield_scope="仅全按按住时可暂停辅助图层",
        ui_yield_actual="UNKNOWN", optical_flash="UNKNOWN",
    )


def decode_history(raw):
    """TTH1 stores the next physical slot, not the last shot's index."""
    require(len(raw) == HISTORY_HEADER.size + HISTORY_CAPACITY * LAYOUT.size, "TTH1 长度错误")
    magic, count, next_slot = HISTORY_HEADER.unpack_from(raw)
    require(magic == b"TTH1", "TTH1 标识错误")
    require(0 < count <= HISTORY_CAPACITY and next_slot < HISTORY_CAPACITY and
            (count == HISTORY_CAPACITY or next_slot == count), "TTH1 条数或写入位置异常")
    rows = []
    for i in range(count):
        slot = (next_slot - count + i) % HISTORY_CAPACITY
        offset = HISTORY_HEADER.size + slot * LAYOUT.size
        row = unpack(raw[offset:offset + LAYOUT.size], origin=HISTORY_ORIGIN)
        require(not rows or 0 < elapsed(row["seq"], rows[-1]["seq"]) < 0x80000000,
                "TTH1 序号重复或倒序")
        rows.append(row)
    return rows


def decode_ae(parent, data):
    """Only the native predicate can report a match. Equality alone never proves it."""
    require(data[:64] == parent and len(data)>=72, "明细和主记录不属于同一拍")
    magic, total = AE_HEADER.unpack_from(data, 64)
    n = min(total, 21)
    require(magic == b"AET1" and total and len(data) == 72 + n*AE_ROW.size, "曝光记录长度不符")
    rows = []
    for i, fields in enumerate(AE_ROW.iter_unpack(data[72:])):
        dt, ok, phase, issued, request, frame, source = fields[:7]
        detail, source_detail, source_phase, consistent = fields[-4:]
        require(ok in (0,1) and consistent in (0,1) and
                (not rows or dt >= rows[-1]["elapsed_ms"]), "曝光记录时间或标志无效")
        require(not consistent or (phase==source_phase and frame==source and detail==source_detail),
                "曝光来源标记不一致")
        rows.append(dict(index=total if i==n-1 else i+1, elapsed_ms=dt, native_match=bool(ok),
                         frame_phase=phase, frame_detail=detail, request_key=request,
                         frame_key=frame, issued_key=issued, source_key=source,
                         target=fields[7:10], reported=fields[10:13], source=fields[13:16],
                         source_phase=source_phase, source_detail=source_detail,
                         source_consistent=bool(consistent)))
    return dict(checks=total, omitted=total-n, first_group=rows)


def decode_manual(flash, warnings):
    kind, raw = flash["last_ttl"]
    require(kind == 4, "flash.last_ttl 类型错误：应为 BLOB")
    log = unpack(raw)
    aux = flash.get("ae_first")
    if aux and log["mode"] == MODES[1]:
        try:
            require(aux[0] == 4, "曝光记录类型错误")
            log["ae_trace"] = decode_ae(raw, aux[1])
        except ValueError as err:
            warnings.append(f"已忽略曝光明细，{err}")
    return log


def load(root, *, history_only=False):
    root = Path(root)
    require(not root.is_symlink() and root.is_dir(), "请选择本地离线包目录")
    folder = root / "LUTISTA" if root.name.upper() != "LUTISTA" else root
    require(not folder.is_symlink(), "不接受 LUTISTA 符号链接")
    if not folder.exists():
        folder = root
    require(folder.is_dir(), "LUTISTA 不是普通目录")
    generation, name, modules, warnings = load_latest_kv(folder)
    flash = modules.get("flash", {})
    log, errors = {}, []
    # A damaged optional key cannot hide the other one. Never mix A/B
    # generations or attach the manually kept AE trace to a history row.
    if "ttl_history" in flash:
        try:
            kind, raw = flash["ttl_history"]
            require(kind == 4, "类型错误：应为 BLOB")
            log.update(history=decode_history(raw), history_schema="TTH1",
                       history_capacity=HISTORY_CAPACITY)
        except ValueError as err:
            errors.append(f"flash.ttl_history 无法读取：{err}")
    if not history_only and "last_ttl" in flash:
        try:
            log.update(decode_manual(flash, warnings))
        except ValueError as err:
            errors.append(f"手动记录无法读取：{err}")
    keys = "flash.ttl_history" if history_only else "flash.last_ttl 或 flash.ttl_history"
    require(log, "。".join(errors) or f"最新有效配置没有 {keys}（回电提示不含计时）")
    warnings.extend(errors)
    return dict(file=name, config_generation=generation, warnings=warnings, **log)


def duration(value):
    return "未取得" if value is None else f"{value} ms" if value else "<1 ms"


def validity(row):
    if row["camera_timing_valid"]:
        return "机内计时有效"
    if not row["submitted"]:
        return "仅诊断：原厂中断或未匹配"
    if row["flags"] & T_JOINED:
        return "仅诊断：隔离调度实验"
    if row["flags"] & T_SECOND:
        return "仅诊断：第二组曝光未确认"
    return "仅诊断：首组曝光未确认"


def describe(log):
    for warning in log["warnings"]:
        print("注意：" + warning)
    source = f"{log['file']}  配置第 {log['config_generation']} 代"
    if "history" in log:
        print(f"{source}，自动汇总 {len(log['history'])}/{log['history_capacity']} 拍（旧 → 新）")
        print("序号  TTL 单拍  灯位（用户标注）  " + " / ".join(label for _, label in STAGES) + "  有效性")
        for row in log["history"]:
            times = " / ".join(duration(row["timing_ms"][key]) for key, _ in STAGES)
            print(f"#{row['seq']}  {row['mode']}  {row['position']}  {times}  {validity(row)}")
        print("仅记录机内流程，光学发闪：UNKNOWN")
        if "seq" not in log:
            return
        print()
    print(f"{source}，TTL1 序号 {log['seq']}")
    print(log["record_origin"])
    print(f"{log['mode']}  {log['position']}  {log['position_source']}")
    print(f"辅助图层让出条件{'已满足' if log['ui_yield_armed'] else '未满足'}，"
          f"{log['ui_yield_scope']}，实际让出 {log['ui_yield_actual']}")
    submit = "已提交机内参数" if log["submitted"] else "原厂中断或未匹配"
    print(f"{submit}，首组 AE {log['first_group_ae']}")
    if log["flags"] & T_JOINED:
        print("此条来自隔离调度实验。")
    if log["flags"] & T_SECOND:
        print("第二组曝光生效状态未知。")
    if not log["camera_timing_valid"]:
        print("以下仅供诊断，不计入有效相机性能。")
    for key, label in STAGES:
        print(f"{label}：{duration(log['timing_ms'][key])}")
    print(f"观测期间原厂测光调度：{log['native_meter_turns']} 次"
          f"（两组等待阶段分别 {log['wait1_turns']} / {log['wait2_turns']} 次）")
    print(f"等待串口回复的查询共 {log['uart_pending_polls']} 次")
    if history:=log.get("ae_trace"):
        rows=history["first_group"]
        print(f"首组曝光核对 {history['checks']} 次，保存 {len(rows)} 条，"
              f"末次原厂匹配{'成功' if rows[-1]['native_match'] else '未确认'}")
    print(f"光学发闪：{log['optical_flash']}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path, help="本地离线包目录（不是存储卡或挂载点）")
    parser.add_argument("--json", action="store_true")
    parser.add_argument("--history", action="store_true", help="只读自动汇总（不要求手动保留）")
    args = parser.parse_args()
    try:
        report = load(args.root, history_only=args.history)
    except (OSError, ValueError) as exc:
        parser.exit(1, f"{exc}\n")
    if args.json:
        print(json.dumps(report, ensure_ascii=False, indent=2))
    else:
        describe(report)


if __name__ == "__main__":
    main()
