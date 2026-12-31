# 机顶灯单拍计时回放

使用独立 MC892 环境的 tests/mc892_lutista 作为 SUITE，RESULT 选择新目录。只在虚拟卡内写入设置。

```sh
python3 -B tools/build_lutista.py --build-only --with-flash
python3 -B tests/flash_timing/history.py --suite "$SUITE" --out "$RESULT"
```

默认连续记录两次单拍，在菜单保存并重新载入，核对下一次拍摄的序号和 A/B 两份记录。可换新目录后加 `--shots 13` 检查 12 条环形历史。加 `--keep-first` 保留第一拍的手选明细。软件事件不代表实际闪光时间。
