# Render the PaDesk logo directly from the same SVG as Qt.
from pathlib import Path
import shutil
from PySide6.QtSvg import QSvgRenderer
from PySide6.QtGui import QImage, QPainter, QColor
root=Path(__file__).resolve().parent.parent
out=root/'public'
for name in ('harbor.svg', 'padesk.svg'):
    shutil.copyfile(root.parent/'desktop'/'assets'/name, out/name)
svg=QSvgRenderer(str(out/'padesk.svg'))
assert svg.isValid()
for n in [180,192,512]:
    image=QImage(n,n,QImage.Format.Format_ARGB32)
    image.fill(QColor('#101723'))
    painter=QPainter(image)
    svg.render(painter)
    painter.end()
    assert image.save(str(out/f'icon-{n}.png'))
