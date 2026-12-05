#!/usr/bin/env python3
"""XIMG.PY - roda na VM do WSL (Linux), nao no SODOS.

Remonta uma imagem esparsa do volume a partir do arquivo do CHKDISK /X
(boot, area reservada, FATs, raiz e clusters de pastas; o resto fica em
zero) e roda o fsck.fat -n nela, para comparar com o relatorio do CHKDISK.
O fsck.fat -n nao grava; e a imagem e uma copia, o disco nunca e tocado.

  python3 XIMG.PY /z/D.X /tmp/d.img          so monta a imagem
  python3 XIMG.PY /z/D.X /tmp/d.img fsck     monta e roda fsck.fat -n -v

O fsck.fat vem do dosfstools (apt-get install dosfstools). Como os dados
dos arquivos nao vao na exportacao, nao use -t nem -V na imagem.
"""
import os, struct, subprocess, sys


def monta(xarq, img):
    with open(xarq, 'rb') as f, open(img, 'wb') as o:
        h = f.read(16)
        if len(h) < 16 or h[:8] != b'CHKDSKX1':
            sys.exit('%s nao e um arquivo do CHKDISK /X' % xarq)
        tam = struct.unpack('<Q', h[8:])[0]
        o.truncate(tam)  # esparso: so ocupa o que for escrito
        n = gravados = 0
        while True:
            r = f.read(12)
            if len(r) < 12:
                break
            pos, ln = struct.unpack('<QI', r)
            d = f.read(ln)
            if len(d) < ln:
                print('aviso: o arquivo acaba no meio de um registro (exportacao incompleta)')
                break
            o.seek(pos)
            o.write(d)
            n += 1
            gravados += ln
    print('%s: volume de %d bytes, %d trechos, %d MB de estruturas' % (img, tam, n, gravados >> 20))


if __name__ == '__main__':
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    monta(sys.argv[1], sys.argv[2])
    if len(sys.argv) > 3 and sys.argv[3] == 'fsck':
        r = subprocess.run(['fsck.fat', '-n', '-v', sys.argv[2]])
        sys.exit(r.returncode)
