import csv, sys, collections
def L(p):
    d = collections.OrderedDict()
    for r in csv.DictReader(open(p)):
        d.setdefault(r['key'], r)
    return d
def cmp(a, b, show=True):
    A, B = L(a), L(b); diff = []
    for k in A:
        x, y = A[k], B.get(k)
        if y is None or (x['state'], x['reason'], x['rt']) != (y['state'], y['reason'], y['rt']): diff.append((k, x['state'], x['reason'][:60], x['rt'], y['state'] if y else None, y['reason'][:60] if y else None, y['rt'] if y else None))
    print(a.split('/')[-1], 'vs', b.split('/')[-1], 'rows', len(A), 'differing', len(diff))
    if show:
        for d in diff[:40]: print('  ', d)
    return diff
if __name__ == '__main__':
    for s in sys.argv[1:]: cmp('dev_' + s + '.csv', 'new_' + s + '.csv')
