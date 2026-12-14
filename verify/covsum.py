import pickle,sys,glob,re
sys.path.insert(0,'../translator')
g=pickle.load(open('cfg.pkl','rb'))
hit=set(int(l,16) for l in open(sys.argv[1]) if l.strip())
labels=set()
for f in glob.glob('../src/avcore_code*.c'):
    labels|=set(int(x,16) for x in re.findall(r'AV_COV\(0x([0-9a-f]{8})u\)',open(f).read()))
fs=g['funcs']
print('blocks', len(labels), 'hit', len(hit&labels), '%.1f%%'%(100*len(hit&labels)/len(labels)))
print('functions', len(fs), 'entered', len([f for f in fs if f in hit]))
eng=[f for f in fs if f<0x100412b0]; print('engine functions',len(eng),'entered',len([f for f in eng if f in hit]))
el=[l for l in labels if l<0x100412b0]; print('engine blocks',len(el),'hit',len([l for l in el if l in hit]))
