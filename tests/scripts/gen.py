import random, io, sys
random.seed(int(sys.argv[1]))
tok = ["A","B","01","1","2","99","1001","-","0","1","2","X","abc","999999999","学1楼",
       "0"*50, "9"*80, "A-01-1-01", "?", "00"]
lines = []
for _ in range(300):
    k = random.choice([0,1,2,3,4,5,6,6,6,6,7,8,9,12])
    parts = [random.choice(tok) for _ in range(k)]
    if random.random() < 0.05:
        parts.append("Z"*3000)
    lines.append(" ".join(parts))
print("\n".join(lines))
