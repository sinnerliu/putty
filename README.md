# PuTTY 绿色便携版 (Portable)

基于 PuTTY 官方源码改造的**绿色便携版本**。所有配置存储在 exe 同目录下，免安装、不写注册表，拷贝即用。

## ✨ 特性

- **纯绿色便携** — 所有会话、主机密钥、随机数种子等配置保存在 exe 同目录的 `config/` 文件夹中，不接触系统注册表
- **即开即用** — 解压到任意目录或 U 盘即可使用，无需安装
- **完整工具链** — 包含 PuTTY 全家桶 6 个核心工具
- **系统兼容** — 原生支持 Windows 7 / 8 / 10 / 11 及各版本 Windows Server
- **自动构建** — 通过 GitHub Actions 自动编译发布，保证可复现

## 📦仓库说明

```shell
src: putty源代码
putty-portable-config.patch: patch文件
```

## 📦 包含工具

| 工具 | 说明 |
|------|------|
| `putty.exe` | SSH / Telnet / Serial 终端客户端 |
| `pageant.exe` | SSH 密钥代理（身份验证代理） |
| `puttygen.exe` | SSH 密钥生成与管理工具 |
| `pscp.exe` | 命令行 SCP 文件传输工具 |
| `psftp.exe` | 命令行 SFTP 文件传输工具 |
| `plink.exe` | 命令行 SSH 连接工具（可用于脚本自动化） |

## 🚀 使用方法

### 下载

前往 [Releases](https://github.com/sinnerliu/putty/releases) 页面下载最新版本的 `putty-portable-windows-x64.zip`。

### 使用

1. 解压 zip 包到任意目录
2. 直接运行 `putty.exe` 即可
3. 所有配置会自动保存在同目录下的 `config/` 文件夹中

### 目录结构

```
putty-portable/
├── putty.exe              # SSH 终端
├── pageant.exe            # 密钥代理
├── puttygen.exe           # 密钥生成器
├── pscp.exe               # SCP 传输
├── psftp.exe              # SFTP 传输
├── plink.exe              # 命令行 SSH
├── LICENCE.txt            # 许可证
├── 使用说明.txt            # 便携版说明
└── config/                # 配置目录（自动生成）
    ├── sessions/          # 保存的会话
    ├── sshhostcas/        # SSH 主机 CA 证书
    ├── hostkeys           # 已信任的主机密钥
    └── randseed           # 随机数种子
```

### 迁移

将整个文件夹复制到新电脑或 U 盘即可，所有会话配置随身携带。

## 🔧 技术实现

本项目通过改写 `windows/storage.c` 实现便携化：

- **原版**：所有配置读写注册表 `HKEY_CURRENT_USER\Software\SimonTatham\PuTTY`
- **便携版**：改为读写 exe 同目录下的 `config/` 文件夹，使用 INI 风格的纯文本文件存储
- 会话名称通过百分号编码确保文件名在 Windows 文件系统中合法

## 🏗️ 自行编译

### 环境要求

- Windows 系统
- CMake 3.x 以上
- Visual Studio（含 MSVC 编译器）

### 编译步骤

```bash
# 配置
cmake -B build -S src -DCMAKE_BUILD_TYPE=Release -A x64

# 编译
cmake --build build --config Release --parallel
```

编译产物位于 `build/` 目录下各子目录中。

## 📄 许可证

本项目基于 PuTTY 官方源码修改，遵循 [MIT 许可证](src/LICENCE)。

PuTTY is copyright 1997-2026 Simon Tatham.
