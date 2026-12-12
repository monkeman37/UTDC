import numpy as np, sys
for fn in sys.argv[1:]:
    a = np.fromfile(fn, dtype=np.int16).reshape(-1, 2)[:, 0].astype(np.int32)
    B=441; nb=len(a)//B; e=np.abs(a[:nb*B].reshape(nb,B)).mean(1)
    gaps=[]
    for i in range(1,nb-30):
        if e[i]<20 and e[i-1]>300:
            j=i
            while j<nb and e[j]<20: j+=1
            if j<nb and e[j]>300 and 3<=j-i<=100: gaps.append((round(i/100,2),(j-i)*10))
    print(fn, gaps)
