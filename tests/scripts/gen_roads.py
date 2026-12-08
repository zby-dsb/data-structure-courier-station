import random, sys
random.seed(int(sys.argv[1]))
name = ["驿站1", "驿站2", "学1楼", "学9楼", "青年教师 公寓", "A", "X" * 40,
        "-", "0", "999999999", "?" * 3, "孤楼甲"]
num = ["0", "-1", "1", "100", "1000000", "1000001", "150.5", "abc", "",
       "9" * 80, "+5", "1e9"]
lines = []
for _ in range(300):
    k = random.choice([0, 1, 2, 2, 3, 3, 3, 3, 4, 5])
    parts = []
    for _ in range(k):
        if random.random() < 0.5:
            parts.append(random.choice(name))
        else:
            parts.append(random.choice(num))
    if random.random() < 0.05:
        parts.append("Z" * 3000)
    lines.append(" ".join(parts))
print("\n".join(lines))
