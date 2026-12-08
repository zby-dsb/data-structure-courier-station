# ---------------------------------------------------------------------------
# Makefile —— 数据结构课程设计
# 目标编译器：Code::Blocks 自带 TDM-GCC 5.1.0（C99，32 位）
# 用法（cmd）：
#     set PATH=D:\c语言\CodeBlocks\MinGW\bin;%PATH%
#     mingw32-make
#     bin\courier.exe
# 说明：obj/ 与 bin/ 已预建；recipe 中不含依赖 shell 的命令，sh 与 cmd 下均可运行。
# ---------------------------------------------------------------------------

# 注意：make 内建 CC=cc，用 ?= 无法覆盖，必须用 :=
CC      := gcc
CFLAGS  ?= -std=c99 -O2 -Wall -Wextra -Wno-unused-parameter -Isrc
LDFLAGS ?=

SRCDIR := src
OBJDIR := obj
BINDIR := bin
TARGET := $(BINDIR)/courier.exe

SRCS := $(wildcard $(SRCDIR)/*.c)
HDRS := $(wildcard $(SRCDIR)/*.h)
OBJS := $(patsubst $(SRCDIR)/%.c,$(OBJDIR)/%.o,$(SRCS))

ifeq ($(SRCS),)
$(error src/ 下没有 .c 源文件，无法编译)
endif

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(OBJS) -o $(TARGET) $(LDFLAGS)

$(OBJDIR)/%.o: $(SRCDIR)/%.c $(HDRS)
	$(CC) $(CFLAGS) -c $< -o $@

# 清理中间文件。注意：recipe 用的是 rm，只在 sh（Git Bash / MSYS2）下有效；
# 在 cmd 里 mingw32-make clean 会静默无效（'-' 前缀吞掉报错），此时请手动删 obj\ 与 bin\。
# （不要在这里加中文 echo：Makefile 经 UTF-8 传给 cmd 会变成乱码）
clean:
	-rm -f $(OBJDIR)/*.o $(TARGET)

# 一键演示：按固定剧本跑 功能1 -> 功能2 -> 功能3 -> T4，全程无需输入（第 5 步）
# cmd / PowerShell 下用 make demo；Git Bash 下用 make demo-sh（两者的可执行文件写法不同）
demo: $(TARGET)
	$(TARGET) --demo

demo-sh: $(TARGET)
	./$(TARGET) --demo

.PHONY: all clean demo demo-sh
