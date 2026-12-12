import numpy as np, sys
for fn in sys.argv[1:]:
    a = np.fromfile(fn, dtype=np.int16).reshape(-1, 2)[:, 0].astype(np.int32)
    sr = 44100; B = 441  # 10 ms blocks
    nb = len(a) // B
    blocks = a[:nb * B].reshape(nb, B)
    loud = np.abs(blocks).mean(1) > 200
    h = {}
    rep = np.zeros(nb, bool)
    for i in range(nb):
        if not loud[i]: continue
        k = blocks[i].tobytes()
        j = h.get(k)
        if j is not None and 10 <= i - j <= 300: rep[i] = True
        h[k] = i
    # silence gaps inside loud regions
    runs = []; i = 0
    while i < nb:
        if rep[i]:
            j = i
            while j < nb and rep[j]: j += 1
            if j - i >= 5: runs.append((i / 100, (j - i) * 10))
            i = j
        else: i += 1
    print(fn, f"{nb/100:.1f}s audio, {loud.sum()/100:.1f}s loud, repeated-audio runs (start s, ms):", runs[:20], len(runs))
