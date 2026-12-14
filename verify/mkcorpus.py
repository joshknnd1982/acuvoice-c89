"""Build a test corpus: corpus/NNNN.txt plus corpus/NNNN.flags."""
import os, random, re, glob, sys

OUT = sys.argv[1] if len(sys.argv) > 1 else 'corpus'
N_PROSE = int(sys.argv[2]) if len(sys.argv) > 2 else 300
os.makedirs(OUT, exist_ok=True)
SEED = int(sys.argv[3]) if len(sys.argv) > 3 else 1234
rnd = random.Random(SEED)
MODES = sys.argv[4].split(',') if len(sys.argv) > 4 else ['sndfil']

hand = [
    "Hello world. This is a test.",
    "The quick brown fox jumps over the lazy dog.",
    "On March 3rd, 1999, I paid $42.50 for 3 books at 10:30 a.m.!",
    "Dr. Smith lives at 221B Baker St.; his phone is 555-1234.",
    "Call 1-800-555-0199 or (617) 555-0123 ext. 42 before 5 p.m.",
    "The temperature fell to -12 degrees, i.e. 10.4 F, on Jan. 2, 2001.",
    "It costs $1,234,567.89, or roughly 1.2 million dollars.",
    "Numbers: 0 1 2 3 4 5 6 7 8 9 10 11 12 13 19 20 21 99 100 101 999 1000 1001 99999 1000000 1000000000 1000000000000.",
    "Ordinals: 1st 2nd 3rd 4th 11th 12th 13th 21st 22nd 23rd 101st 1000th.",
    "Fractions and decimals: 1/2, 3/4, 0.5, .75, 3.14159, 2.0, 100.001.",
    "Percentages: 50%, 12.5%, 100 % and -3%.",
    "Times: 12:00, 1:05 pm, 23:59:59, 7:30a.m., noon.",
    "Dates: 12/25/1999, 1/1/00, 2000-01-01, Mon., Tues., Wed. Thurs. Fri. Sat. Sun.",
    "Units: 5 ft. 3 in., 10 lbs, 3 inches, 6 feet, 2 pounds, 4 kg.",
    "Symbols: a+b=c, x*y, 5 > 3, 2 < 4, 7 ^ 2, back\\slash, pipe|bar, under_score, tilde~, #hash, @at, &amp.",
    "Abbreviations: Mr. Mrs. Ms. Jr. Sr. Prof. Gen. Capt. St. Ave. Blvd. Inc. Ltd. Co. Corp. etc. vs. e.g.",
    "ALL CAPS SENTENCE WITH ACRONYMS LIKE NASA, FBI, IBM AND HTML.",
    "Mixed CaSe WoRdS and camelCaseIdentifiers and snake_case_names.",
    "Contractions: I'm, you're, he's, she'd, we'll, they've, can't, won't, shouldn't've, it'll've.",
    "Possessives: John's book, the children's toys, the Joneses' house, its tail.",
    "Hyphenated: well-known, mother-in-law, state-of-the-art, twenty-one, re-enter.",
    "Questions? Exclamations! Ellipsis... Semicolons; colons: dashes -- and em-dashes.",
    "\"Quoted text,\" she said, 'and single quotes.' (Parenthetical) [brackets] {braces}.",
    "URLs and email: http://www.acuvoice.com/index.html and info@example.com.",
    "Roman numerals: Chapter IV, Louis XIV, World War II, Super Bowl XXXIII.",
    "Phone: 555.1234, zip 02139-4307, SSN-like 123-45-6789, IP 192.168.0.1.",
    "Money: $5, $5.00, $0.99, 99 cents, 1 dollar, 2 dollars, $1M, $3.5 billion.",
    "Very long word: supercalifragilisticexpialidocious antidisestablishmentarianism pneumonoultramicroscopicsilicovolcanoconiosis.",
    "Repeated punctuation!!! ??? ... ,,, ;;; ::: --- ___ ***",
    "Tabs\tand\tnewlines\nare\r\nwhitespace   with   multiple   spaces.",
    "",
    " ",
    ".",
    "a",
    "I",
    "OK",
    "123",
    "$",
    "%",
    "\\",
    "Word" * 60,
    "x " * 400,
    "1234567890" * 10,
    "The year 1066, 1492, 1776, 1812, 1865, 1914, 1945, 1969, 2000, 2010 and 2525.",
    "Accented: caf\xe9 na\xefve r\xe9sum\xe9 \xfcber se\xf1or fa\xe7ade \xc5ngstr\xf6m.",
    "High bytes: \x80\x81\x9f\xa0\xbf\xc0\xff end.",
    "Control chars: \x01\x02\x07\x1b end.",
    "Numbers with commas 1,000 10,000 100,000 1,000,000 and spaces 1 000 000.",
    "Negative -1 -2.5 -100 and plus +7.",
    "Scientific 6.02e23 and 1E-9.",
    "Version numbers 3.02 and 1.2.3 and v2.",
    "Street numbers 1600 Pennsylvania Ave. NW, Washington, D.C. 20500.",
    "Big numbers 123456789012 and 9999999999999999.",
    "Mixed alnum: 4x4 B52 R2D2 MP3 Y2K 3D 24/7 9-to-5 A1.",
    "He said: \"Wait\u2026\" then left.".encode('latin1', 'replace').decode('latin1'),
]
tagged = [
    "Normal speed. \\spd=250\\ Faster speech now. \\spd=100\\ Slow speech.",
    "Pitch test \\pit=200\\ high pitch \\pit=60\\ low pitch.",
    "Volume \\vol=10000\\ quiet \\vol=65535\\ loud.",
    "Pause \\pau=1000\\ after a long pause \\pau=0\\ none.",
    "Context \\ctx=\"address\"\\ 1600 Pennsylvania Ave. \\ctx=\"normal\"\\ done.",
    "Bookmark \\mrk=1\\ one \\mrk=2\\ two \\mrk=99999\\ end.",
    "Prosody \\prt=\"excited\"\\ wow \\prt=\"calm\"\\ okay \\prt=\"monotone\"\\ flat.",
    "Comment \\com=this is ignored\\ visible text.",
    "Rms \\rms=1\\ on \\rms=0\\ off.",
    "Unknown tag \\xyz=5\\ and malformed \\pau=\\ and \\\\ double backslash.",
    "\\spd=180\\\\pit=120\\\\vol=40000\\Stacked tags here.",
    "Styles: \\prt=\"business\"\\ business \\prt=\"emphatic\"\\ emphatic \\prt=\"stock\"\\ AAPL 123.5 \\prt=\"html\"\\ <b>bold</b>.",
]

files = sorted(glob.glob('/usr/share/common-licenses/*')) + sorted(glob.glob('/usr/share/doc/*/copyright'))
prose = []
for f in files:
    try:
        t = open(f, 'rb').read().decode('latin1')
    except Exception:
        continue
    for para in re.split(r'\n\s*\n', t):
        para = para.strip()
        if 40 <= len(para) <= 1500:
            prose.append(para)
rnd.shuffle(prose)
if SEED != 1234:
    hand = []; tagged = tagged * 2

items = []
for t in hand:
    for fl in (0, 1):
        items.append((t, fl))
for t in tagged:
    items.append((t, 2)); items.append((t, 3)); items.append((t, 0))
for t in prose[:N_PROSE]:
    items.append((t, rnd.choice((0, 1))))
# random token soup
words = re.findall(r"[A-Za-z][a-z']+", ' '.join(prose[:200]))
for i in range(60):
    n = rnd.randint(1, 40)
    toks = []
    for _ in range(n):
        r = rnd.random()
        if r < 0.7: toks.append(rnd.choice(words))
        elif r < 0.8: toks.append(str(rnd.randint(0, 10 ** rnd.randint(1, 9))))
        elif r < 0.9: toks.append(rnd.choice(list(".,;:!?-'\"()$%&/")))
        else: toks.append(''.join(chr(rnd.randint(33, 255)) for _ in range(rnd.randint(1, 6))))
    items.append((' '.join(toks), rnd.choice((0, 1, 2, 3))))

for i, (t, fl) in enumerate(items):
    open('%s/%04d.txt' % (OUT, i), 'wb').write(t.encode('latin1', 'replace'))
    open('%s/%04d.flags' % (OUT, i), 'w').write(str(fl))
    open('%s/%04d.mode' % (OUT, i), 'w').write(rnd.choice(MODES))
print(len(items), 'items')
