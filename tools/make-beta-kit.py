"""Build a synthetic field-test ZIP and check the published queries against a packaged CLI."""
import argparse
import csv
import hashlib
import io
import os
import re
from pathlib import Path
import subprocess
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
SAMPLES = {
    "财务部/第三季度/季度报告.txt": "财务部 · CW-031\n",
    "研发部/第三季度/季度报告.txt": "研发部 · YF-072\n",
    "研发部/季度报告 草稿.txt": "草稿 · DRAFT\n",
    "档案室/年度 报告.txt": "年度归档 · ARCHIVE\n",
    "档案室/Report.TXT": "Mixed case\n",
    "研发部/进度表.csv": "事项,数量\n复核,7\n",
    "不收录/排除样本.txt": "设置排除目录后，这个文件不应出现在结果中。\n",
    "受限目录/验收记录.txt": "权限恢复后可见 · ACCESS\n",
    ".隐藏/隐藏样本.txt": "隐藏项\n",
    "华南地区/项目资料/2026年/第三季度/需求评审与会议纪要/会议纪要（内部讨论与修订稿）.txt": "长路径示例\n",
}
CASES = ["离线安装与版本", "中文查询", "同名定位", "复制粘贴", "筛选与空结果", "排除与重启",
         "增量更新", "同名替换", "撤权与恢复", "显示与缩放", "后台与唤起", "监听受限",
         "目录移动与重启", "连续保存与退出", "机械盘启动与后台占用",
         "多目录写入与改名", "扫描期间操作与暂停", "路径与通配符", "快速改词与回车",
         "多线程搜索和大列表", "多词搜索与排序选中项", "大列表反向与滚动显示"]


def validate(kit, cli, folder, deb=None):
    with tempfile.TemporaryDirectory() as tmp:
        with zipfile.ZipFile(kit) as archive:
            archive.extractall(tmp)
        base = Path(tmp) / folder
        root = base / "样本"
        if deb:
            if (base / deb.name).read_bytes() != deb.read_bytes():
                raise ValueError("Bundled installer differs from the release asset")
            subprocess.run(["sha256sum", "-c", deb.name + ".sha256"], cwd=base, check=True)
        env = dict(os.environ, XDG_CONFIG_HOME=tmp, LC_ALL="C.UTF-8")
        reports = []
        quarters = []
        for query, expected in [("报告", 4), ("报告 !草稿", 3), ("季度报告.txt", 2),
                                ("path:财务部 报告", 1), ('"年度 报告"', 1), ("ext:csv", 1),
                                ("隐藏样本", 0), ("无此文件XYZ", 0), ("排除样本", 1), ("验收记录", 1),
                                ("会议纪要", 2), ("report", 1), ("报", 4),
                                ("季度 报告", 3), ("报告 季度", 3), ("报告 季度 !草稿", 2),
                                ("*报告*.txt", 4), ("报告 ext:txt", 4), ("季度 报告 !草稿", 2),
                                ("path:财务部/第三季度 报告", 1), ("path:研发部 季度报告 !草稿", 1)]:
            data = subprocess.check_output([cli, "--root", root, "--null", query], env=env)
            results = [Path(os.fsdecode(s)) for s in data.split(b"\0") if s]
            if len(results) != expected:
                raise ValueError((query, expected, results))
            if query == "季度 报告":
                quarters = results
            if query == "报告 季度" and results != quarters:
                raise ValueError("Reordering search terms changed results")
            if query == "报告 季度 !草稿" and results != [p for p in quarters if "草稿" not in p.name]:
                raise ValueError("Unexpected result when excluding drafts")
            if query == "*报告*.txt":
                reports = results
            if query == "报告 ext:txt" and reports != results:
                raise ValueError("Report sample order differs")
            if query.startswith("path:") and results[0].read_text().strip() != (
                    "研发部 · YF-072" if "研发部" in query else "财务部 · CW-031"):
                raise ValueError("Wrong department for " + query)
            if query == "季度报告.txt" and {p.read_text().strip() for p in results} != {"财务部 · CW-031", "研发部 · YF-072"}:
                raise ValueError("Unexpected contents of same-name reports")
        if subprocess.check_output([cli, "--root", root, "--exclude", root / "不收录", "排除样本"], env=env):
            raise ValueError("Excluded sample is visible")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cli", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--deb", type=Path, help="include the checked installer in an offline kit")
    args = parser.parse_args()
    cli = args.cli.resolve()
    version = subprocess.check_output([cli, "--version"]).decode().strip().split()[-1]
    beta = re.search(r"-beta\.(\d+)", version)
    folder = "SlothFind-Beta" + beta.group(1) if beta else "SlothFind"
    records = io.StringIO()
    writer = csv.writer(records)
    writer.writerow(["编号", "项目", "版本", "镜像构建号", "桌面会话", "分辨率与缩放",
                     "结论（通过/失败/降级/未测）", "实际结果与复现步骤", "证据位置"])
    for number, case in enumerate(CASES, 1):
        writer.writerow([number, case, version, "", "", "", "未测", "", ""])
    with zipfile.ZipFile(args.output, "w") as archive:
        def add(name, data):
            item = zipfile.ZipInfo(folder + "/" + name, (2026, 12, 12, 0, 0, 0))
            item.external_attr = (0o40755 if name.endswith("/") else 0o100644) << 16
            archive.writestr(item, data, zipfile.ZIP_DEFLATED)
        for name, content in SAMPLES.items():
            add("样本/" + name, content)
        add("粘贴区/", "")
        add("使用指南.md", (ROOT / "docs/QUICKSTART.md").read_bytes())
        add("实机测试.md", (ROOT / "docs/BETA-TESTS.md").read_bytes())
        add("测试记录.csv", records.getvalue().encode("utf-8-sig"))
        if args.deb:
            data = args.deb.read_bytes()
            digest = hashlib.sha256(data).hexdigest()
            add(args.deb.name, data)
            add(args.deb.name + ".sha256", f"{digest}  {args.deb.name}\n".encode())
    validate(args.output, cli, folder, args.deb)
    print("Validated 22 queries, exclusions and both same-name files in", args.output)


if __name__ == "__main__":
    main()
