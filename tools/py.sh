# Sourced by the deploy scripts: PY = a Python 3 that really runs. On Windows a bare `python` may be the Microsoft Store
# stub, which prints "Python" and exits 49 (2026-12-13: deploy_server.sh failed that way); then the launcher or an
# installed pythoncore is used. PY set by the caller wins.
if [ -z "${PY:-}" ]; then
  for _py in python python3 py "${LOCALAPPDATA:-/nonexistent}"/Python/pythoncore-*/python.exe; do
    if "$_py" -c "import sys; sys.exit(0 if sys.version_info[0] == 3 else 1)" >/dev/null 2>&1; then PY=$_py; break; fi
  done
  unset _py
  PY=${PY:-python}
fi
