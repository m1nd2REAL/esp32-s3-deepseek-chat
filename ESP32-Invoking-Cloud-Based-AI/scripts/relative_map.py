import locale
import os

Import("env")

# Windows Xtensa ld 无法打开包含中文的绝对路径，保留 map 原输出目录。
if os.name == "nt":
    # merge-bin 使用 subprocess.run(..., text=True)，按系统首选编码解码；加 :replace 防止特殊字符报错。
    os.environ["PYTHONIOENCODING"] = f"{locale.getpreferredencoding(False)}:replace"
    # SCons 外部命令（如 esptool upload）由 PlatformIO 按 UTF-8 管道读取，需输出 UTF-8 以支持中文路径与进度条字符 \u2591。
    env["ENV"] = dict(env["ENV"])
    env["ENV"]["PYTHONIOENCODING"] = "utf-8:replace"
    build_dir = os.path.relpath(env.subst("$BUILD_DIR"), env.subst("$PROJECT_DIR"))
    for index, flag in enumerate(env["LINKFLAGS"]):
        if str(flag).startswith("-Wl,-Map="):
            env["LINKFLAGS"][index] = f'-Wl,-Map="{build_dir}/${{PROGNAME}}.map"'
