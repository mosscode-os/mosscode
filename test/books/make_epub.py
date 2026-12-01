#!/usr/bin/env python3
"""Writes the test book "Flechten und Moose.epub" (EPUB 3 with navigation,
style sheet, headings, emphasis, a list and a footnote link) next to this
script. The text is our own. Run it again after changing the text; the
output is committed (stable: fixed timestamps)."""
import os
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "Flechten und Moose.epub")

CHAPTERS = [
    ("Am Waldrand", [
        "Wer im Herbst am Waldrand entlanggeht, sieht zuerst die Farben der Blätter. Erst wer stehen bleibt, "
        "bemerkt das <em>Grün darunter</em>: Moose auf den Steinen, auf den Wurzeln, auf dem morschen Zaunpfahl, "
        "der seit Jahren niemandem mehr etwas abgrenzt.",
        "Moose haben keine Wurzeln im eigentlichen Sinn. Sie halten sich mit feinen Fäden fest und nehmen Wasser "
        "über ihre ganze Oberfläche auf. Deshalb sind sie nach einem Regen so prall und leuchtend und nach einer "
        "trockenen Woche so grau und unscheinbar, als wären sie gestorben. Sie sind es nicht. Sie warten.",
        "Ein Polster aus Moos kann ein Vielfaches seines eigenen Gewichts an Wasser speichern. Für den Wald ist "
        "das ein Schwamm, der langsam abgibt, was er bei Regen aufgenommen hat.<a href=\"#fn1\" id=\"r1\">¹</a>",
    ]),
    ("Die Flechte am Stein", [
        "Neben dem Moos wächst oft etwas, das man leicht übersieht: eine Flechte, flach wie aufgemalt, gelb, grau "
        "oder fast schwarz. Eine Flechte ist <strong>kein einzelnes Lebewesen</strong>, sondern eine Gemeinschaft "
        "aus einem Pilz und einer Alge.",
        "Der Pilz gibt Halt und schützt vor dem Austrocknen, die Alge bildet mit dem Licht Zucker, von dem beide "
        "leben. So besiedeln Flechten Orte, an denen keiner von beiden allein bestehen könnte:",
        "<ul><li>blanken Fels im Hochgebirge,</li><li>Grabsteine und Dachziegel,</li><li>die Rinde alter "
        "Obstbäume.</li></ul>",
        "Flechten wachsen langsam, manche nur wenige Millimeter im Jahr. Ein Fleck so groß wie eine Hand kann "
        "älter sein als das Haus, an dessen Mauer er sitzt.",
    ]),
    ("Zeit haben", [
        "Was Moose und Flechten gemeinsam haben, ist Geduld. Sie drängen sich nicht vor, sie warten auf den "
        "nächsten Regen, das nächste Frühjahr, das nächste Jahrzehnt.",
        "Vielleicht ist das der Grund, warum man so ruhig wird, wenn man sich ein Moospolster aus der Nähe "
        "ansieht. Es hat Zeit. Und für einen Augenblick hat man sie auch.",
        "<p class=\"note\" id=\"fn1\"><a href=\"#r1\">¹</a> Darum legen Gärtner Moos gern zwischen Pflanzen, die "
        "es feucht mögen.</p>",
    ]),
]

CSS = """body { margin: 0; }
h1 { font-size: 1.5em; margin-top: 1em; margin-bottom: 0.8em; }
p { text-indent: 1.2em; margin: 0; }
p.first { text-indent: 0; }
p.note { font-size: 0.85em; text-indent: 0; margin-top: 1em; }
li { margin-left: 1.5em; }
"""


def chapter(i, title, paras):
    body = []
    for j, p in enumerate(paras):
        if p.startswith("<"):
            body.append(p)
        else:
            cls = ' class="first"' if j == 0 else ""
            body.append(f"<p{cls}>{p}</p>")
    return f"""<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE html>
<html xmlns="http://www.w3.org/1999/xhtml" xml:lang="de" lang="de">
<head><title>{title}</title><link rel="stylesheet" type="text/css" href="style.css"/></head>
<body>
<h1 id="k{i}">{i}. {title}</h1>
{chr(10).join(body)}
</body>
</html>
"""


def main():
    items = "\n".join(f'    <item id="c{i}" href="c{i}.xhtml" media-type="application/xhtml+xml"/>'
                      for i in range(1, len(CHAPTERS) + 1))
    spine = "\n".join(f'    <itemref idref="c{i}"/>' for i in range(1, len(CHAPTERS) + 1))
    nav_items = "\n".join(f'      <li><a href="c{i}.xhtml">{i}. {t}</a></li>'
                          for i, (t, _) in enumerate(CHAPTERS, 1))
    files = {
        "META-INF/container.xml": """<?xml version="1.0" encoding="UTF-8"?>
<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container">
  <rootfiles><rootfile full-path="OEBPS/content.opf" media-type="application/oebps-package+xml"/></rootfiles>
</container>
""",
        "OEBPS/content.opf": f"""<?xml version="1.0" encoding="UTF-8"?>
<package xmlns="http://www.idpf.org/2007/opf" version="3.0" unique-identifier="id">
  <metadata xmlns:dc="http://purl.org/dc/elements/1.1/">
    <dc:identifier id="id">urn:uuid:6d6f6f73-636f-6465-0000-000000000001</dc:identifier>
    <dc:title>Flechten und Moose</dc:title>
    <dc:creator>Mosscode</dc:creator>
    <dc:language>de</dc:language>
    <meta property="dcterms:modified">2026-12-01T00:00:00Z</meta>
  </metadata>
  <manifest>
    <item id="nav" href="nav.xhtml" media-type="application/xhtml+xml" properties="nav"/>
    <item id="css" href="style.css" media-type="text/css"/>
{items}
  </manifest>
  <spine>
{spine}
  </spine>
</package>
""",
        "OEBPS/nav.xhtml": f"""<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE html>
<html xmlns="http://www.w3.org/1999/xhtml" xmlns:epub="http://www.idpf.org/2007/ops" lang="de">
<head><title>Inhalt</title></head>
<body>
  <nav epub:type="toc"><h1>Inhalt</h1>
    <ol>
{nav_items}
    </ol>
  </nav>
</body>
</html>
""",
        "OEBPS/style.css": CSS,
    }
    for i, (t, paras) in enumerate(CHAPTERS, 1):
        files[f"OEBPS/c{i}.xhtml"] = chapter(i, t, paras)
    stamp = (2026, 12, 1, 0, 0, 0)
    with zipfile.ZipFile(OUT, "w") as z:
        z.writestr(zipfile.ZipInfo("mimetype", stamp), "application/epub+zip", compress_type=zipfile.ZIP_STORED)
        for name, text in files.items():
            z.writestr(zipfile.ZipInfo(name, stamp), text.encode("utf-8"), compress_type=zipfile.ZIP_DEFLATED)
    print(OUT)


if __name__ == "__main__":
    main()
