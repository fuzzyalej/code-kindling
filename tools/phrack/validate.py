#!/usr/bin/env python3
"""Structural check of the generated EPUBs: zip CRCs, "mimetype" first and
stored, container.xml / OPF / nav / NCX present, every XHTML/XML file
well-formed, every manifest item present. Prints total size.

    python3 -I tools/phrack/validate.py /tmp/phrack/out
"""
import zipfile, sys, os, xml.etree.ElementTree as ET
bad = 0; total = 0
for fn in sorted(os.listdir(sys.argv[1])):
    if not fn.endswith('.epub'): continue
    p = os.path.join(sys.argv[1], fn); total += os.path.getsize(p)
    z = zipfile.ZipFile(p); errs = []
    if z.testzip(): errs.append('crc')
    first = z.infolist()[0]
    if first.filename != 'mimetype' or first.compress_type != 0 or z.read('mimetype') != b'application/epub+zip' or first.extra: errs.append('mimetype')
    names = set(z.namelist())
    for req in ('META-INF/container.xml','OEBPS/content.opf','OEBPS/nav.xhtml','OEBPS/toc.ncx'):
        if req not in names: errs.append('missing '+req)
    for n in names:
        if n.endswith(('.xhtml','.opf','.ncx','.xml')):
            try: ET.fromstring(z.read(n))
            except ET.ParseError as e: errs.append(f'{n}: {e}')
    opf = ET.fromstring(z.read('OEBPS/content.opf'))
    ns={'o':'http://www.idpf.org/2007/opf'}
    for it in opf.find('o:manifest',ns):
        if 'OEBPS/'+it.get('href') not in names: errs.append('manifest missing '+it.get('href'))
    if errs: bad += 1; print(fn, errs[:5])
print('bad', bad, 'total MB', round(total/1e6,1))
sys.exit(1 if bad else 0)
