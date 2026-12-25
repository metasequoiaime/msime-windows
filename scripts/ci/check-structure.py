import sys

sys.dont_write_bytecode = True

if sys.version_info < (3, 11):
    sys.exit("结构检查需要 Python 3.11 或更新版本（用到 tomllib）")

from structure_checks.runner import main

for stream in (sys.stdout, sys.stderr):
    stream.reconfigure(encoding="utf-8")
sys.exit(main())
