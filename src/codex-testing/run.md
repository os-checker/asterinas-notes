# 构建、复跑与单例筛选

## 复跑已有镜像

宿主机上已有运行中的 `kernel-dev` 容器，仓库挂在 `/asterinas`。
确认当前提交、镜像及其内置的测试归档匹配后执行：

```bash
docker exec -w /asterinas kernel-dev bash -lc '
  set -e
  test "$(git -c safe.directory=/asterinas rev-parse HEAD)" = 565f8b6ab79770b6fd66866fd32b4276b1c193c8
  test -s target/nixos/asterinas.img
  SMP=4 MEM=16G make run_nixos NIXOS_TEST_SUITE=llm-coding-agents NIXOS_TEST_TIMEOUT=60min
'
```

外层框架只报告一个 `codex_full_suite`。它逐行读取编译进驱动的
[all.txt](https://github.com/asterinas/asterinas/blob/565f8b6ab79770b6fd66866fd32b4276b1c193c8/test/nixos/tests/llm-coding-agents/codex/testcases/all.txt)，
跳过注释和空行，每次只选一个测试。下一次启动会覆盖仓库根目录的 `qemu.log`，应先保存日志。
在宿主机仓库根目录执行以下检查，逐项核对二进制、用例名和顺序：

```bash
python3 - <<'PY'
from pathlib import Path
import re
p = Path('test/nixos/tests/llm-coding-agents/codex/testcases/all.txt')
expected = [tuple(map(str.strip, line.split('|'))) for line in p.read_text().splitlines()
            if line.strip() and not line.lstrip().startswith('#')]
log = re.sub(r'\x1b\[[0-9;?]*[A-Za-z]', '', Path('qemu.log').read_text(errors='replace'))
passed = re.findall(r'PASS +\[ *[.0-9]+s\] (\S+) (\S+)', log)
assert passed == expected and len(set(passed)) == len(expected) > 0
print(len(passed))
PY
```

### 从源码构建

首次在宿主机的 Asterinas 仓库中拉取分支。PR 后续可能更新，复现时以固定提交为准。

```bash
gh pr checkout 4484 -R asterinas/asterinas --branch pr-4484
git rev-parse HEAD
docker exec -it -w /asterinas kernel-dev bash -l
```

以下是容器内的标准构建流程。先构建归档，再生成镜像，否则镜像可能不含 `/opt/codex-tests`。
只调整清单里的开关时可复用已有镜像。

```bash
cd /asterinas
export CARGO_NET_GIT_FETCH_WITH_CLI=true CARGO_NET_RETRY=6
bash test/nixos/tests/llm-coding-agents/codex/build-nextest-archive.sh
ls -lh target/codex/codex-nextest-archive.tar.zst
make nixos NIXOS_TEST_SUITE=llm-coding-agents NIXOS_DISK_SIZE_IN_MB=40960 RELEASE=1
```

本机归档约 1.3 GiB。下载 V8、ICU 的完整 Git 历史很慢，本次用临时 Git 包装脚本按子模块锁定提交浅拉取。
标准安装脚本需要 loop 设备和挂载权限。本机非特权容器报 `losetup: cannot find an unused loop device`，
所以本次没有验证标准安装流程。实际做法是沿用安装器的 `nix-build` 参数构建系统，
用 `nix copy` 复制系统闭包并设置 system profile，再用 `parted` 分出 EFI 和根分区，
用 `mkfs.ext2 -d` 写入根目录。GRUB 首次找不到内核，改用 `grub-mkstandalone` 把内核和 initrd
嵌入 EFI 文件，再用 `mcopy` 放入 FAT 分区后成功启动。测试驱动和 Codex 源码未改动。

## 在客机里补测单个用例

宿主机执行以下命令，不传测试套件名，直接进入客机。快照模式会在关机时丢弃磁盘写入。

```bash
docker exec -it -w /asterinas kernel-dev bash -lc '
  set -e
  wrapper=$(mktemp)
  trap "unlink $wrapper" EXIT
  printf "%s\n" "#!/bin/sh" "exec qemu-system-x86_64 -snapshot \"\$@\"" > "$wrapper"
  chmod +x "$wrapper"
  QEMU_BIN="$wrapper" SMP=4 MEM=16G make run_nixos
'
```

看到 `root@asterinas` 后，在**客机**执行。下面的 `list` 只枚举测试。
`run` 用精确匹配限制到一个用例，允许显式选中 ignored 测试，并保留成功用例的标准错误输出以识别提前返回。

```bash
a=/opt/codex-tests/archive/target
codex_nextest() {
  local action=$1
  shift
  cargo nextest "$action" --config-file /opt/codex-tests/nextest.toml \
    --binaries-metadata "$a/nextest/binaries-metadata.json" \
    --cargo-metadata "$a/nextest/cargo-metadata.json" \
    --target-dir-remap "$a" --workspace-remap /opt/codex-tests/src/codex-rs "$@"
}
codex_nextest list --message-format json > /tmp/codex-list.json
codex_case() {
  codex_nextest run -E "binary_id(=$1) & test(=$2)" --run-ignored all \
    --no-fail-fast --hide-progress-bar --failure-output immediate --success-output immediate
}
codex_case codex-linux-sandbox proxy_lifecycle::tests::rejects_listener_bound_to_all_interfaces
```

本次自动采集时还在每次 `cargo nextest run` 前加了 `timeout -k 5s 120s`。
完成后在客机执行 `poweroff`。如果内核 panic，客机内的超时命令也无法继续工作，需从宿主机查看 `qemu-serial.log`。

## 扩展抽样

第二批以同一份 all.txt 为准，选出注释行中的 codex-cli、codex-exec、codex-tui 和 codex-linux-sandbox，
剔除[首批记录](initial.md)中已执行的 7 个对应集成测试。共 110 个，每个进程只匹配一项。
完整选择器见[补测明细](cases.md)。不要将多个 `FAIL` 字样当成多次失败，nextest 会在摘要里重复打印失败项。
本次按每个命令的退出码和单项 Summary 核对结果，同时检查 stdout 和 stderr。

用可写源码做对照时，在独立快照客机里执行以下命令，再将上方函数的
`--workspace-remap` 参数改为 `/tmp/src`。仅改变源码位置不会重写编译进测试程序的绝对路径。

```bash
cp -r /opt/codex-tests/src/codex-rs /tmp/src
chmod -R u+w /tmp/src
```

## 长筛选条件与中断恢复

每次只向交互式客机发送一个精确筛选条件。把数百个 `test()` 拼成一条命令曾使客机 shell 停在 `>` 续行提示，nextest 没有启动。看到续行提示时可用 Ctrl-C 返回 shell，再用较短命令执行。

自动运行时，应在宿主机为每个用例记录完整选择器、退出码和输出，并把已完成清单写入文件。每次启动客机都使用新的日志文件，若超时或客机 panic，保留正在执行的用例和串口日志，从最后一个未取得退出码的用例恢复。带 `-snapshot` 的客机重启后文件系统更改会丢失。退出码 124 表示外部超时，不能计作 nextest 失败。
