#!/usr/bin/env python3
"""
Strict Hangzhou Dianzi University (HDU) Graduation Thesis Proposal (.docx) generator.
Matches every detail of the official HDU template and writing specifications:
- Paper size: A4 (21.0cm x 29.7cm = 11906 x 16838 twips)
- Margins: Left 3.0cm (1701 twips), Right/Top/Bottom 2.5cm (1417 twips)
- Body text: Xiaosi (12pt = 24 half-pt) SimSun (宋体) for Chinese,
             Times New Roman Xiaosi (12pt) for English/numbers,
             standard character spacing (w:spacing w:val="0"),
             exact 20pt line spacing (w:line="400" w:lineRule="exact"),
             2-character first-line indent (w:firstLineChars="200").
- Superscript support for in-text citations (<sup>[1]</sup>, <sup>[11-13]</sup>).
- Cover page: Exact HDU title & 7 underlined fields centered on Page 1 (no page number via titlePg).
- Exact section headings & punctuation matching pages 3-7 of the official template.
- Tables 1-3: Academic three-line tables (三线表) fitted cleanly within A4 printable width.
- Section 4: Exact 10-row dashed-border progress table matching template page 6.
- Section 5: GB/T 7714-2015 hanging-indent references (15 refs, 13 foreign, 6 journal papers).
- Section 6: Exact 7-column review table + signature + 2027 年 1 月 6 日 on dedicated final page.
- Footer: Centered Times New Roman page number starting on body pages (suppressed on cover).
"""
import re
import zipfile
from pathlib import Path
from xml.sax.saxutils import escape

W_NS = "http://schemas.openxmlformats.org/wordprocessingml/2006/main"


def rpr_xml(
    size_half_pt=24,
    bold=False,
    east_asia="宋体",
    ascii_font="Times New Roman",
    superscript=False,
):
    parts = [
        f'<w:rFonts w:ascii="{ascii_font}" w:hAnsi="{ascii_font}" w:eastAsia="{east_asia}" w:cs="{ascii_font}"/>',
        f'<w:sz w:val="{size_half_pt}"/>',
        f'<w:szCs w:val="{size_half_pt}"/>',
        '<w:spacing w:val="0"/>',
    ]
    if bold:
        parts.append("<w:b/>")
        parts.append("<w:bCs/>")
    if superscript:
        parts.append('<w:vertAlign w:val="superscript"/>')
    return "<w:rPr>" + "".join(parts) + "</w:rPr>"


def _emit_run(text, size_half_pt, bold, east_asia, ascii_font, superscript=False):
    if not text:
        return ""
    return (
        f"<w:r>{rpr_xml(size_half_pt, bold, east_asia, ascii_font, superscript=superscript)}"
        f'<w:t xml:space="preserve">{escape(text)}</w:t></w:r>'
    )


def make_runs(text, size_half_pt=24, base_bold=False, east_asia="宋体", ascii_font="Times New Roman"):
    bold_tokens = re.split(r"(\*\*.*?\*\*)", text)
    out = []
    for tok in bold_tokens:
        if not tok:
            continue
        is_bold = base_bold
        content = tok
        if tok.startswith("**") and tok.endswith("**") and len(tok) > 4:
            is_bold = True
            content = tok[2:-2]

        sub_tokens = re.split(r"(<sup>.*?</sup>|`[^`]+`)", content)
        for sub in sub_tokens:
            if not sub:
                continue
            if sub.startswith("<sup>") and sub.endswith("</sup>"):
                out.append(
                    _emit_run(sub[5:-6], size_half_pt, is_bold, east_asia, ascii_font, superscript=True)
                )
            elif sub.startswith("`") and sub.endswith("`") and len(sub) >= 2:
                out.append(_emit_run(sub[1:-1], size_half_pt, is_bold, east_asia, ascii_font))
            else:
                out.append(_emit_run(sub, size_half_pt, is_bold, east_asia, ascii_font))
    return "".join(out)


def paragraph_xml(
    text="",
    size_half_pt=24,
    bold=False,
    east_asia="宋体",
    ascii_font="Times New Roman",
    align="both",
    first_line_chars=0,
    hanging_twips=0,
    left_twips=0,
    line_twips=400,
    line_rule="exact",
    space_before=0,
    space_after=0,
    page_break_before=False,
    keep_next=False,
):
    ppr = []
    if page_break_before:
        ppr.append("<w:pageBreakBefore/>")
    if keep_next:
        ppr.append("<w:keepNext/>")
    ppr.append(
        f'<w:spacing w:before="{space_before}" w:after="{space_after}" '
        f'w:line="{line_twips}" w:lineRule="{line_rule}"/>'
    )
    ind_attrs = []
    if left_twips:
        ind_attrs.append(f'w:left="{left_twips}"')
    if hanging_twips:
        ind_attrs.append(f'w:hanging="{hanging_twips}"')
    elif first_line_chars:
        ind_attrs.append(f'w:firstLineChars="{first_line_chars}"')
        ind_attrs.append(f'w:firstLine="{int(first_line_chars * 2.4)}"')
    if ind_attrs:
        ppr.append("<w:ind " + " ".join(ind_attrs) + "/>")
    if align:
        ppr.append(f'<w:jc w:val="{align}"/>')
    runs = make_runs(text, size_half_pt, bold, east_asia, ascii_font) if text else ""
    return f"<w:p><w:pPr>{''.join(ppr)}</w:pPr>{runs}</w:p>"


def make_cover_page():
    """Exact HDU cover page fitting cleanly on Page 1."""
    blocks = []
    blocks.append(paragraph_xml("", line_twips=400, align="center", space_before=800))
    blocks.append(
        paragraph_xml(
            "杭州电子科技大学",
            size_half_pt=48,  # 24pt 黑体加粗
            bold=True,
            east_asia="黑体",
            align="center",
            line_twips=720,
            line_rule="exact",
            space_before=200,
            space_after=180,
        )
    )
    blocks.append(
        paragraph_xml(
            "毕业设计（论文）开题报告",
            size_half_pt=40,  # 20pt 黑体加粗
            bold=True,
            east_asia="黑体",
            align="center",
            line_twips=640,
            line_rule="exact",
            space_before=60,
            space_after=760,
        )
    )

    cover_rows = [
        ("题　目", "面向 Vulkan 的 C++ 单源计算与渲染"),
        ("", "统一编程框架设计与实现"),
        ("学　院", "数媒文法学院"),
        ("专　业", "数字媒体技术"),
        ("姓　名", "邵锐"),
        ("班　级", "23330111"),
        ("学　号", "23081036"),
        ("指导教师", "曹伟娟"),
    ]
    tbl = [
        "<w:tbl>",
        "<w:tblPr>"
        '<w:tblW w:w="7400" w:type="dxa"/>'
        '<w:jc w:val="center"/>'
        "<w:tblBorders>"
        '<w:top w:val="none"/><w:left w:val="none"/><w:bottom w:val="none"/>'
        '<w:right w:val="none"/><w:insideH w:val="none"/><w:insideV w:val="none"/>'
        "</w:tblBorders>"
        "<w:tblCellMar>"
        '<w:top w:w="0" w:type="dxa"/><w:left w:w="80" w:type="dxa"/>'
        '<w:bottom w:w="20" w:type="dxa"/><w:right w:w="80" w:type="dxa"/>'
        "</w:tblCellMar>"
        "</w:tblPr>",
        '<w:tblGrid><w:gridCol w:w="1800"/><w:gridCol w:w="5600"/></w:tblGrid>',
    ]
    for label, val in cover_rows:
        tbl.append(
            '<w:tr><w:trPr><w:trHeight w:val="620" w:hRule="exact"/><w:cantSplit/></w:trPr>'
            '<w:tc><w:tcPr><w:tcW w:w="1800" w:type="dxa"/><w:vAlign w:val="bottom"/>'
            '<w:tcBorders><w:top w:val="none"/><w:left w:val="none"/><w:bottom w:val="none"/><w:right w:val="none"/></w:tcBorders></w:tcPr>'
            + paragraph_xml(
                label,
                size_half_pt=28,
                bold=True,
                east_asia="黑体",
                align="center",
                line_twips=420,
                line_rule="exact",
                space_after=40,
            )
            + "</w:tc>"
            '<w:tc><w:tcPr><w:tcW w:w="5600" w:type="dxa"/><w:vAlign w:val="bottom"/>'
            '<w:tcBorders><w:top w:val="none"/><w:left w:val="none"/><w:bottom w:val="single" w:sz="6" w:space="0" w:color="000000"/><w:right w:val="none"/></w:tcBorders></w:tcPr>'
            + paragraph_xml(
                val,
                size_half_pt=28,
                bold=True,
                east_asia="黑体",
                align="center",
                line_twips=420,
                line_rule="exact",
                space_after=40,
            )
            + "</w:tc></w:tr>"
        )
    tbl.append("</w:tbl>")
    blocks.append("".join(tbl))
    return "".join(blocks)


def make_table(
    headers,
    rows,
    col_widths,
    font_size_half_pt=21,
    dashed=False,
    three_line=False,
    row_height=360,
    row_heights=None,
    bold_col0=False,
    header_shade=False,
    center_all=False,
    col_aligns=None,
):
    total_w = sum(col_widths)
    if three_line:
        tbl_borders = (
            '<w:tblBorders>'
            '<w:top w:val="single" w:sz="12" w:space="0" w:color="000000"/>'
            '<w:left w:val="none"/>'
            '<w:bottom w:val="single" w:sz="12" w:space="0" w:color="000000"/>'
            '<w:right w:val="none"/>'
            '<w:insideH w:val="none"/>'
            '<w:insideV w:val="none"/>'
            "</w:tblBorders>"
        )
    else:
        border_style = "dashed" if dashed else "single"
        tbl_borders = (
            "<w:tblBorders>"
            f'<w:top w:val="{border_style}" w:sz="6" w:space="0" w:color="000000"/>'
            f'<w:left w:val="{border_style}" w:sz="6" w:space="0" w:color="000000"/>'
            f'<w:bottom w:val="{border_style}" w:sz="6" w:space="0" w:color="000000"/>'
            f'<w:right w:val="{border_style}" w:sz="6" w:space="0" w:color="000000"/>'
            f'<w:insideH w:val="{border_style}" w:sz="4" w:space="0" w:color="000000"/>'
            f'<w:insideV w:val="{border_style}" w:sz="4" w:space="0" w:color="000000"/>'
            "</w:tblBorders>"
        )

    tbl = [
        "<w:tbl>",
        f"<w:tblPr>"
        f'<w:tblW w:w="{total_w}" w:type="dxa"/>'
        '<w:jc w:val="center"/>'
        f"{tbl_borders}"
        "<w:tblCellMar>"
        '<w:top w:w="60" w:type="dxa"/><w:left w:w="80" w:type="dxa"/>'
        '<w:bottom w:w="60" w:type="dxa"/><w:right w:w="80" w:type="dxa"/>'
        "</w:tblCellMar>"
        "</w:tblPr>",
        "<w:tblGrid>" + "".join(f'<w:gridCol w:w="{w}"/>' for w in col_widths) + "</w:tblGrid>",
    ]

    line_twips = 280 if three_line else 320

    def build_row(cells, r_h, is_header=False, force_bold=False):
        r = [
            f'<w:tr><w:trPr><w:trHeight w:val="{r_h}" w:hRule="atLeast"/>'
            f'{"<w:tblHeader/>" if is_header else ""}<w:cantSplit/></w:trPr>'
        ]
        for idx, val in enumerate(cells):
            shd = '<w:shd w:val="clear" w:color="auto" w:fill="F2F2F2"/>' if (is_header and header_shade) else ""
            tc_borders = ""
            if three_line and is_header:
                tc_borders = (
                    "<w:tcBorders>"
                    '<w:bottom w:val="single" w:sz="6" w:space="0" w:color="000000"/>'
                    "</w:tcBorders>"
                )
            if center_all or is_header:
                align = "center"
            elif col_aligns and idx < len(col_aligns):
                align = col_aligns[idx]
            else:
                align = "left"

            is_b = is_header or force_bold or (bold_col0 and idx == 0)
            if dashed and (is_header or idx in (0, 2)):
                ea_font = "黑体"
            elif (not three_line and not dashed) and (is_header or idx == 0):
                ea_font = "黑体"
            else:
                ea_font = "宋体"

            r.append(
                f'<w:tc><w:tcPr><w:tcW w:w="{col_widths[idx]}" w:type="dxa"/>'
                f'<w:vAlign w:val="center"/>{tc_borders}{shd}</w:tcPr>'
                + paragraph_xml(
                    val,
                    size_half_pt=font_size_half_pt,
                    bold=is_b,
                    east_asia=ea_font,
                    align=align,
                    line_twips=line_twips,
                    line_rule="atLeast",
                )
                + "</w:tc>"
            )
        r.append("</w:tr>")
        return "".join(r)

    if headers:
        hdr_h = row_heights[0] if row_heights else row_height
        tbl.append(build_row(headers, hdr_h, is_header=True))
    for r_idx, row in enumerate(rows):
        force_b = len(headers) == 7 and headers[0] == "考核点" and r_idx == 0
        if row_heights and (r_idx + 1) < len(row_heights):
            r_h = row_heights[r_idx + 1]
        else:
            r_h = row_height
        tbl.append(build_row(row, r_h, is_header=False, force_bold=force_b))
    tbl.append("</w:tbl>")
    return "".join(tbl)


def build_docx(md_path: Path, docx_path: Path):
    lines = md_path.read_text(encoding="utf-8").splitlines()
    body_blocks = [make_cover_page()]

    i = 0
    while i < len(lines) and not lines[i].startswith("## 一、"):
        i += 1

    first_major_section = True
    in_references = False
    in_review_section = False

    while i < len(lines):
        line = lines[i].strip()
        if not line or line == "---":
            i += 1
            continue

        # Major section heading (严格与模板一级标题字样、标点一致)
        if line.startswith("## "):
            title = line[3:].strip()
            in_references = title.startswith("五、")
            in_review_section = title.startswith("六、")

            if title.startswith("一、"):
                title = title.rstrip("：:")
            else:
                title = title.rstrip("：:") + "："

            body_blocks.append(
                paragraph_xml(
                    title,
                    size_half_pt=24,  # 小四号 (12pt) 黑体加粗, 与模板一致
                    bold=True,
                    east_asia="黑体",
                    align="left",
                    line_twips=400,
                    line_rule="exact",
                    space_before=160 if not (first_major_section or in_review_section) else 0,
                    space_after=80,
                    page_break_before=first_major_section or in_review_section,
                    keep_next=True,
                )
            )
            first_major_section = False
            i += 1
            continue

        # Sub-heading ### (小四号黑体加粗, 行距 20 磅)
        if line.startswith("### "):
            body_blocks.append(
                paragraph_xml(
                    line[4:].strip(),
                    size_half_pt=24,
                    bold=True,
                    east_asia="黑体",
                    align="left",
                    line_twips=400,
                    line_rule="exact",
                    space_before=100,
                    space_after=40,
                    keep_next=True,
                )
            )
            i += 1
            continue

        # Table captions #### 表 1 ...
        if line.startswith("#### "):
            caption = line[5:].strip()
            body_blocks.append(
                paragraph_xml(
                    caption,
                    size_half_pt=21,  # 五号宋体加粗居中表题
                    bold=True,
                    east_asia="宋体",
                    align="center",
                    line_twips=360,
                    line_rule="exact",
                    space_before=100,
                    space_after=40,
                    keep_next=True,
                )
            )
            i += 1
            continue

        # Markdown table
        if line.startswith("|"):
            tbl_lines = []
            while i < len(lines) and lines[i].strip().startswith("|"):
                tbl_lines.append(lines[i].strip())
                i += 1
            parsed = []
            for tl in tbl_lines:
                cells = [c.strip() for c in tl.strip("|").split("|")]
                if all(re.fullmatch(r":?-+:?", c.replace(" ", "")) for c in cells):
                    continue
                parsed.append(cells)
            if parsed:
                headers = parsed[0]
                rows = parsed[1:]
                ncols = len(headers)
                # Printable width for A4 (11906) - Left 3cm (1701) - Right 2.5cm (1417) = 8788 twips
                if ncols == 3 and headers[0] == "序号":
                    col_w = [1100, 2900, 4780]
                    body_blocks.append(
                        make_table(
                            headers,
                            rows,
                            col_w,
                            font_size_half_pt=24,
                            dashed=True,
                            three_line=False,
                            row_height=460,
                            bold_col0=True,
                            header_shade=False,
                            center_all=True,
                        )
                    )
                elif ncols == 7 and headers[0] == "考核点":
                    col_w = [1080, 1450, 1550, 1300, 1200, 1100, 1100]
                    body_blocks.append(
                        make_table(
                            headers,
                            rows,
                            col_w,
                            font_size_half_pt=24,
                            dashed=False,
                            three_line=False,
                            row_heights=[560, 560, 1300],
                            bold_col0=True,
                            header_shade=False,
                            center_all=True,
                        )
                    )
                elif ncols == 4:
                    col_w = [1750, 2450, 2400, 2180]
                    body_blocks.append(
                        make_table(
                            headers,
                            rows,
                            col_w,
                            font_size_half_pt=20,
                            three_line=True,
                            row_height=340,
                            col_aligns=["left", "left", "left", "left"],
                        )
                    )
                elif ncols == 5:
                    col_w = [1150, 1600, 1800, 2000, 2230]
                    body_blocks.append(
                        make_table(
                            headers,
                            rows,
                            col_w,
                            font_size_half_pt=18,
                            three_line=True,
                            row_height=340,
                            col_aligns=["center", "left", "left", "left", "left"],
                        )
                    )
                elif ncols == 6:
                    col_w = [1750, 1450, 1650, 1750, 1080, 1100]
                    body_blocks.append(
                        make_table(
                            headers,
                            rows,
                            col_w,
                            font_size_half_pt=18,
                            three_line=True,
                            row_height=340,
                            col_aligns=["left", "left", "left", "left", "center", "center"],
                        )
                    )
                else:
                    w = 8780 // ncols
                    body_blocks.append(
                        make_table(headers, rows, [w] * ncols, font_size_half_pt=21, three_line=True, row_height=360)
                    )
                body_blocks.append(paragraph_xml("", line_twips=140, line_rule="exact"))
            continue

        # References ([1] ... [15]) — Xiaosi SimSun + Times New Roman, 20pt exact line spacing, hanging indent
        if in_references and re.match(r"^\[\d+\]", line):
            body_blocks.append(
                paragraph_xml(
                    line,
                    size_half_pt=24,
                    bold=False,
                    align="both",
                    left_twips=420,
                    hanging_twips=420,
                    line_twips=400,
                    line_rule="exact",
                )
            )
            i += 1
            continue

        # Review signature / date lines (Template page 7)
        if in_review_section and (line.startswith("开题答辩小组负责人签字") or line.startswith("2027 年")):
            body_blocks.append(
                paragraph_xml(
                    line,
                    size_half_pt=24,
                    bold=False,
                    align="right",
                    line_twips=400,
                    line_rule="exact",
                    space_before=720 if "签字" in line else 240,
                )
            )
            i += 1
            continue

        # Table note (*注：...* or 注：...)
        if (line.startswith("*注：") and line.endswith("*")) or line.startswith("注："):
            note_text = line[1:-1] if (line.startswith("*注：") and line.endswith("*")) else line
            body_blocks.append(
                paragraph_xml(
                    note_text,
                    size_half_pt=21,  # 五号宋体表注
                    bold=False,
                    align="both",
                    first_line_chars=200,
                    line_twips=340,
                    line_rule="exact",
                    space_after=80,
                )
            )
            i += 1
            continue

        # Standard body paragraph: 小四号宋体 + Times New Roman, 标准字间距, 行距 20 磅, 首行缩进 2 字符
        body_blocks.append(
            paragraph_xml(
                line,
                size_half_pt=24,
                bold=False,
                align="both",
                first_line_chars=200,
                line_twips=400,
                line_rule="exact",
            )
        )
        i += 1

    # Section properties: A4 (11906 x 16838 twips), Left 3cm (1701), Right/Top/Bottom 2.5cm (1417),
    # titlePg suppresses footer page number on Cover Page (Page 1)
    sect_pr = (
        "<w:sectPr>"
        '<w:footerReference w:type="default" xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships" r:id="rId3"/>'
        '<w:footerReference w:type="first" xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships" r:id="rId4"/>'
        '<w:pgSz w:w="11906" w:h="16838"/>'
        '<w:pgMar w:top="1417" w:right="1417" w:bottom="1417" w:left="1701" w:header="851" w:footer="992" w:gutter="0"/>'
        "<w:titlePg/>"
        '<w:cols w:space="425"/>'
        '<w:docGrid w:type="lines" w:linePitch="312"/>'
        "</w:sectPr>"
    )

    document_xml = (
        '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>'
        f'<w:document xmlns:w="{W_NS}" xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships">'
        "<w:body>"
        + "".join(body_blocks)
        + sect_pr
        + "</w:body></w:document>"
    )

    footer_default_xml = (
        '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>'
        f'<w:ftr xmlns:w="{W_NS}">'
        '<w:p><w:pPr><w:spacing w:before="0" w:after="0" w:line="240" w:lineRule="auto"/><w:jc w:val="center"/></w:pPr>'
        '<w:r><w:rPr><w:rFonts w:ascii="Times New Roman" w:hAnsi="Times New Roman" w:cs="Times New Roman"/><w:sz w:val="21"/><w:szCs w:val="21"/></w:rPr>'
        '<w:fldChar w:fldCharType="begin"/></w:r>'
        '<w:r><w:rPr><w:rFonts w:ascii="Times New Roman" w:hAnsi="Times New Roman" w:cs="Times New Roman"/><w:sz w:val="21"/><w:szCs w:val="21"/></w:rPr>'
        '<w:instrText xml:space="preserve"> PAGE </w:instrText></w:r>'
        '<w:r><w:rPr><w:rFonts w:ascii="Times New Roman" w:hAnsi="Times New Roman" w:cs="Times New Roman"/><w:sz w:val="21"/><w:szCs w:val="21"/></w:rPr>'
        '<w:fldChar w:fldCharType="separate"/></w:r>'
        '<w:r><w:rPr><w:rFonts w:ascii="Times New Roman" w:hAnsi="Times New Roman" w:cs="Times New Roman"/><w:sz w:val="21"/><w:szCs w:val="21"/></w:rPr>'
        '<w:fldChar w:fldCharType="end"/></w:r>'
        "</w:p></w:ftr>"
    )

    footer_first_xml = (
        '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>'
        f'<w:ftr xmlns:w="{W_NS}"><w:p/></w:ftr>'
    )

    content_types_xml = (
        '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>'
        '<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">'
        '<Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>'
        '<Default Extension="xml" ContentType="application/xml"/>'
        '<Override PartName="/word/document.xml" ContentType="application/vnd.openxmlformats-package.document.main+xml"/>'
        '<Override PartName="/word/styles.xml" ContentType="application/vnd.openxmlformats-package.styles+xml"/>'
        '<Override PartName="/word/settings.xml" ContentType="application/vnd.openxmlformats-package.settings+xml"/>'
        '<Override PartName="/word/footer1.xml" ContentType="application/vnd.openxmlformats-package.footer+xml"/>'
        '<Override PartName="/word/footer2.xml" ContentType="application/vnd.openxmlformats-package.footer+xml"/>'
        "</Types>"
    )

    root_rels_xml = (
        '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>'
        '<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">'
        '<Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument" Target="word/document.xml"/>'
        "</Relationships>"
    )

    doc_rels_xml = (
        '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>'
        '<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">'
        '<Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles" Target="styles.xml"/>'
        '<Relationship Id="rId2" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/settings" Target="settings.xml"/>'
        '<Relationship Id="rId3" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/footer" Target="footer1.xml"/>'
        '<Relationship Id="rId4" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/footer" Target="footer2.xml"/>'
        "</Relationships>"
    )

    styles_xml = (
        '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>'
        f'<w:styles xmlns:w="{W_NS}">'
        "<w:docDefaults><w:rPrDefault><w:rPr>"
        '<w:rFonts w:ascii="Times New Roman" w:hAnsi="Times New Roman" w:eastAsia="宋体" w:cs="Times New Roman"/>'
        '<w:sz w:val="24"/><w:szCs w:val="24"/><w:spacing w:val="0"/>'
        '<w:lang w:val="en-US" w:eastAsia="zh-CN"/>'
        "</w:rPr></w:rPrDefault>"
        '<w:pPrDefault><w:pPr><w:spacing w:line="400" w:lineRule="exact"/></w:pPr></w:pPrDefault>'
        "</w:docDefaults>"
        '<w:style w:type="paragraph" w:default="1" w:styleId="Normal">'
        '<w:name w:val="Normal"/><w:qFormat/>'
        "</w:style>"
        "</w:styles>"
    )

    settings_xml = (
        '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>'
        f'<w:settings xmlns:w="{W_NS}">'
        '<w:defaultTabStop w:val="420"/>'
        '<w:characterSpacingControl w:val="compressPunctuation"/>'
        "</w:settings>"
    )

    with zipfile.ZipFile(docx_path, "w", zipfile.ZIP_DEFLATED) as zf:
        zf.writestr("[Content_Types].xml", content_types_xml)
        zf.writestr("_rels/.rels", root_rels_xml)
        zf.writestr("word/_rels/document.xml.rels", doc_rels_xml)
        zf.writestr("word/document.xml", document_xml)
        zf.writestr("word/styles.xml", styles_xml)
        zf.writestr("word/settings.xml", settings_xml)
        zf.writestr("word/footer1.xml", footer_default_xml)
        zf.writestr("word/footer2.xml", footer_first_xml)


def verify_citations_and_stats(md_path: Path):
    text = md_path.read_text(encoding="utf-8")
    sec1_3 = text[text.index("## 一、"):text.index("## 四、")]
    sec5 = text[text.index("## 五、"):text.index("## 六、")]

    # Parse in-text citation order
    first_seen = []
    for m in re.finditer(r"<sup>\[([0-9,\-\s]+)\]</sup>", sec1_3):
        spec = m.group(1)
        for part in spec.split(","):
            part = part.strip()
            if "-" in part:
                a, b = map(int, part.split("-"))
                nums = range(a, b + 1)
            else:
                nums = [int(part)]
            for n in nums:
                if n not in first_seen:
                    first_seen.append(n)

    refs = re.findall(r"^\[(\d+)\]\s+(.+)$", sec5, flags=re.M)
    ref_nums = [int(n) for n, _ in refs]
    assert first_seen == list(range(1, len(refs) + 1)), f"Citation order mismatch: {first_seen} vs 1..{len(refs)}"
    assert ref_nums == list(range(1, len(refs) + 1)), f"Reference list numbers not sequential: {ref_nums}"
    journal_cnt = sum(1 for _, body in refs if "[J]" in body)

    sec1_5 = text[text.index("## 一、"):text.index("## 六、")]
    cjk_1_3 = len(re.findall(r"[\u4e00-\u9fff]", sec1_3))
    non_ws_1_3 = len(re.sub(r"\s+", "", sec1_3))
    cjk_1_5 = len(re.findall(r"[\u4e00-\u9fff]", sec1_5))
    non_ws_1_5 = len(re.sub(r"\s+", "", sec1_5))
    return {
        "refs_total": len(refs),
        "journal_refs": journal_cnt,
        "first_seen": first_seen,
        "cjk_1_3": cjk_1_3,
        "non_ws_1_3": non_ws_1_3,
        "cjk_1_5": cjk_1_5,
        "non_ws_1_5": non_ws_1_5,
    }


if __name__ == "__main__":
    base = Path("/home/yuni/Dev/CcinoGPU/Demo/ThesisBenchmark/Proposal")
    md = base / "开题报告_面向Vulkan的C++单源计算与渲染统一编程框架设计与实现.md"
    docx = base / "开题报告_面向Vulkan的C++单源计算与渲染统一编程框架设计与实现.docx"
    stats = verify_citations_and_stats(md)
    build_docx(md, docx)
    print(f"Generated: {docx} ({docx.stat().st_size} bytes)")
    print(
        f"Refs verified: total={stats['refs_total']}, journal([J])={stats['journal_refs']}, "
        f"order={stats['first_seen']}"
    )
    print(
        f"Body stats (Sec 1-3): CJK={stats['cjk_1_3']}, non-ws={stats['non_ws_1_3']}; "
        f"(Sec 1-5): CJK={stats['cjk_1_5']}, non-ws={stats['non_ws_1_5']}"
    )
