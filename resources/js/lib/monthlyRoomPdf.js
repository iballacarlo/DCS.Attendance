import {
    monthlyRoomCells, monthlyRoomColumns, monthlyRoomLetterhead, monthlyRoomLogo,
    monthlyRoomPeriod, monthlyRoomTitle, noMonthlyRoomSessions,
} from './monthlyRoomReport.js';

export async function makeMonthlyRoomPdf(report, logo) {
    const { jsPDF } = await import('jspdf');
    if (!logo) {
        const image = await fetch(monthlyRoomLogo);
        if (!image.ok) throw new Error('The CvSU logo could not be loaded.');
        logo = new Uint8Array(await image.arrayBuffer());
    }

    const pdf = new jsPDF({ format: 'a4', orientation: 'portrait', unit: 'mm' });
    pdf.setProperties({ title: monthlyRoomTitle });
    const margin = 12;
    const widths = [19, 29, 21, 17, 25, 16, 16, 43];
    const lineHeight = 3.6;
    const padding = 1.7;
    const bottom = pdf.internal.pageSize.getHeight() - 16;
    let y;
    let bodyTop;

    const font = (bold, size, italic = false) => {
        pdf.setFont('helvetica', italic ? 'italic' : bold ? 'bold' : 'normal');
        pdf.setFontSize(size);
    };
    const pdfText = (value) => String(value).replaceAll(' · ', ' - ');
    const wrap = (cells) => cells.map((value, index) => pdf.splitTextToSize(pdfText(value), widths[index] - 2 * padding));
    const drawRow = (lines, heading = false) => {
        const height = Math.max(...lines.map((cell) => cell.length)) * lineHeight + 2 * padding;
        let x = margin;
        font(heading, 8);
        pdf.setDrawColor(175, 183, 177);
        pdf.setLineWidth(0.15);
        if (heading) {
            pdf.setFillColor(236, 243, 238);
            pdf.rect(margin, y, widths.reduce((sum, width) => sum + width, 0), height, 'F');
        }
        lines.forEach((cell, index) => {
            pdf.rect(x, y, widths[index], height);
            if (cell.length) pdf.text(cell, x + padding, y + padding + 2.5, { lineHeightFactor: 1.275 });
            x += widths[index];
        });
        y += height;
    };

    const pageHeader = () => {
        const center = 105;
        const sealWidth = 27;
        let textLeft = center;
        const letterheadY = [13, 18, 23, 27, 31, 35, 41];
        monthlyRoomLetterhead.forEach((line, index) => {
            font([1, 2, 6].includes(index), [9, 12, 10, 8.5, 8.5, 8.5, 10][index], index === 4);
            const halfWidth = pdf.getTextWidth(line) / 2;
            if (index < 6) textLeft = Math.min(textLeft, center - halfWidth);
            pdf.text(line, center, letterheadY[index], { align: 'center' });
            if (index === 5) {
                const underline = letterheadY[index] + 0.65;
                pdf.setDrawColor(0);
                pdf.setLineWidth(0.15);
                pdf.line(center - halfWidth, underline, center + halfWidth, underline);
            }
        });
        pdf.addImage(logo, 'JPEG', textLeft - sealWidth - 4, 11, sealWidth, 24);
        font(true, 13);
        pdf.text(monthlyRoomTitle, 105, 51, { align: 'center' });
        font(false, 9);
        pdf.text(`Room: ${report.filters.room}     Date Covered: ${monthlyRoomPeriod(report.filters)}`, margin, 58);
        pdf.text(pdfText(`Semester: ${report.filters.semester}`), margin, 63);
        y = 67;
        font(true, 8);
        drawRow(wrap(monthlyRoomColumns), true);
        bodyTop = y;
    };
    const newPage = () => {
        pdf.addPage();
        pageHeader();
    };

    pageHeader();
    if (!report.rows.length) {
        font(false, 9);
        pdf.text(noMonthlyRoomSessions, margin + padding, y + 6);
    }

    for (const row of report.rows) {
        font(false, 8);
        const lines = wrap(monthlyRoomCells(row));
        const height = Math.max(...lines.map((cell) => cell.length));
        if (y > bodyTop && y + height * lineHeight + 2 * padding > bottom) newPage();
        const pageLines = Math.floor((bottom - y - 2 * padding) / lineHeight);
        for (let start = 0; start < height; start += pageLines) {
            if (start) newPage();
            drawRow(lines.map((cell) => cell.slice(start, start + pageLines)));
        }
    }

    const pages = pdf.getNumberOfPages();
    for (let page = 1; page <= pages; page++) {
        pdf.setPage(page);
        font(false, 8);
        pdf.text(`Page ${page} of ${pages}`, 198, 287, { align: 'right' });
    }
    return pdf;
}
