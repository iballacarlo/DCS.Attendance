import { formatDate } from './format.js';
import { sessionIndicators } from './classAnalytics.js';

export const reportColumns = ['Date', 'Faculty', 'Subject', 'Section', 'Room', 'Mode', 'Scheduled IN', 'Scheduled OUT', 'Actual IN', 'Actual OUT', 'Late (min)', 'Undertime (min)', 'Status', 'School warning', 'Exclusion'];
export const reportValues = (r) => [formatDate(r.date), r.faculty, r.subject || '', r.section || '', r.room || '', r.class_mode || '', r.scheduled_start, r.scheduled_end, r.time_in || '', r.time_out || '', r.late_minutes, r.early_departure_minutes, sessionIndicators(r).map((item) => item.label).join('; '), r.school_attendance_warning ? 'No School IN' : '', r.exclusion || ''];
export const reportSummary = (r) => [['Expected sessions', r.summary.expected], ['Eligible ended sessions', r.summary.ended], ['Complete', r.summary.complete], ['For review', r.summary.incomplete], ['Absent', r.summary.missed], ['Excluded', r.summary.excluded], ['Completion rate (%)', r.summary.completion_rate], ['On time & full class', r.summary.on_time || 0], ['Late classes', r.summary.late || 0], ['Undertime classes', r.summary.undertime || 0], ['Total late minutes', r.summary.total_late_minutes || 0], ['Total undertime minutes', r.summary.total_undertime_minutes || 0]];
const punctualityNote = 'Class grace periods are 15 minutes after the start for IN and 10 minutes before the end for OUT. Only full minutes beyond these limits count. Unpaired classes are for review.';
const roomColumns = ['Faculty Name', 'Subject', 'Section', 'IN', 'OUT', 'Remarks'];
const roomReportDate = new Intl.DateTimeFormat('en-US', {
    month: 'short', day: 'numeric', year: 'numeric', timeZone: 'UTC',
});

function roomReportHeading({ room, start_date, end_date }) {
    const dateRange = roomReportDate.formatRange(new Date(start_date), new Date(end_date));
    return ['DCS Attendance — Monthly Room Attendance', `Room: ${room}`, `Date Covered: ${dateRange}`];
}

function styleHeading(row) {
    row.font = { bold: true, color: { argb: 'FFFFFFFF' } };
    row.fill = { type: 'pattern', pattern: 'solid', fgColor: { argb: 'FF17543C' } };
}

const roomStatusColors = {
    on_time: ['FFEAF5EE', 'FF176B46'], complete: ['FFEAF5EE', 'FF176B46'],
    late: ['FFFFF6DC', 'FF805B15'], incomplete: ['FFFFF6DC', 'FF805B15'],
    undertime: ['FFEAF2FF', 'FF245995'], missed: ['FFFFF0F0', 'FFB52F37'],
};

const excelTapTime = (value) => {
    if (!value) return null;
    const [hour, minute, second = 0] = value.split(':').map(Number);
    const seconds = hour * 3600 + minute * 60 + second;
    return Number.isFinite(seconds) ? seconds / 86400 : null;
};

function addRoomSession(sheet, session) {
    const indicators = sessionIndicators(session);
    const remarks = [session.date, ...indicators.map(({ label }) => label), session.school_attendance_warning && 'No School IN', session.exclusion];
    const row = sheet.addRow([session.faculty, session.subject || '', session.section || '', excelTapTime(session.time_in), excelTapTime(session.time_out), remarks.filter(Boolean).join(' · ')]);
    const [background, ink] = roomStatusColors[indicators[0].key] || ['FFF3F4F6', 'FF475569'];
    const cell = row.getCell(6);
    cell.fill = indicators.length > 1
        ? { type: 'gradient', gradient: 'angle', degree: 0, stops: [
            { position: 0, color: { argb: background } }, { position: 1, color: { argb: roomStatusColors.undertime[0] } },
        ] }
        : { type: 'pattern', pattern: 'solid', fgColor: { argb: background } };
    cell.font = { bold: true, color: { argb: indicators.length > 1 ? 'FF334155' : ink } };
}

export const reportFilterLabel = (r) => {
    const filters = r.filters || {};
    const month = filters.month ? new Intl.DateTimeFormat('en-PH', { month: 'long', timeZone: 'UTC' }).format(new Date(Date.UTC(Number(filters.year) || 2000, Number(filters.month) - 1, 1))) : null;
    const hidden = new Set(['monthly', 'month', 'year', 'start_date', 'end_date', 'cutoff_start']);
    const parts = month ? [`Month: ${month} ${filters.year}`] : [`Period: ${filters.start_date || ''} – ${filters.end_date || ''}`];
    return parts.concat(Object.entries(filters).filter(([k, v]) => !hidden.has(k) && v != null && v !== '').map(([k, v]) => `${k.replaceAll('_', ' ')}: ${v}`)).join(' | ');
};

export async function makeClassReportWorkbook(report, { roomMonthly = false } = {}) {
    const { default: ExcelJS } = await import('exceljs');
    const workbook = new ExcelJS.Workbook();
    workbook.creator = roomMonthly ? 'DCS Attendance' : 'DCS Attendance & DTR';
    const monthlySessions = roomMonthly ? workbook.addWorksheet('Sessions') : null;
    const summary = workbook.addWorksheet('Summary');
    const heading = roomMonthly ? roomReportHeading(report.filters) : [
        'DCS Attendance & DTR — Class Attendance Report', reportFilterLabel(report),
    ];
    heading.forEach((line) => summary.addRow([line]));
    if (roomMonthly) {
        summary.addRow([`Semester: ${report.filters.semester}`]);
    } else {
        summary.addRow([punctualityNote]).height = 32;
        summary.getRow(2).height = Math.ceil(heading[1].length / 60) * 16 + 8;
    }
    summary.addRow([]);
    reportSummary(report).forEach(([label, value]) => summary.addRow([roomMonthly && label === 'Excluded' ? 'Not required' : label, value]));
    summary.getColumn(1).width = 65; summary.getColumn(2).width = 24;
    summary.getRow(1).height = 30;
    const details = monthlySessions ?? workbook.addWorksheet('Sessions');
    let columnHeading;
    if (roomMonthly) {
        heading.forEach((line) => {
            const row = details.addRow([line]);
            details.mergeCells(`A${row.number}:F${row.number}`);
        });
        details.getRow(1).height = 30;
        columnHeading = details.addRow(roomColumns);
        styleHeading(columnHeading);
        report.rows.forEach((row) => addRoomSession(details, row));
        details.columns.forEach((col, i) => { col.width = [32, 23, 16, 15, 15, 60][i]; });
        details.getColumn(4).numFmt = 'h:mm AM/PM';
        details.getColumn(5).numFmt = 'h:mm AM/PM';
    } else {
        columnHeading = details.addRow(reportColumns);
        report.rows.forEach((r) => details.addRow(reportValues(r)));
        details.columns.forEach((col, i) => { col.width = [12, 30, 28, 18, 14, 16, 16, 16, 16, 16, 14, 16, 18, 20, 30][i]; });
    }
    details.autoFilter = { from: `A${columnHeading.number}`, to: roomMonthly ? `F${details.rowCount}` : 'O1' };
    details.views = [{ state: 'frozen', ySplit: columnHeading.number }];
    const breakdowns = roomMonthly ? [] : [['By Faculty', report.faculty_breakdown], ['By Subject', report.subject_breakdown], ['Daily Trend', report.trend]];
    for (const [title, rows] of breakdowns) {
        const sheet = workbook.addWorksheet(title);
        sheet.addRow(['Label', 'Expected', 'Ended', 'Complete IN/OUT', 'For review', 'Absent', 'Excluded', 'Completion rate (%)', 'On time & full class', 'Late', 'Undertime', 'Late minutes', 'Undertime minutes']);
        rows.forEach((r) => sheet.addRow([title === 'Daily Trend' ? formatDate(r.label) : r.label, r.expected, r.ended, r.complete, r.incomplete, r.missed, r.excluded, r.completion_rate, r.on_time || 0, r.late || 0, r.undertime || 0, r.total_late_minutes || 0, r.total_undertime_minutes || 0]));
        sheet.getColumn(1).width = 40;
        for (let i = 2; i <= 13; i++) sheet.getColumn(i).width = 18;
    }
    workbook.eachSheet((sheet) => {
        styleHeading(sheet.getRow(1));
        sheet.eachRow((row) => { row.alignment = { vertical: 'top', wrapText: true }; });
        sheet.pageSetup = { orientation: 'landscape', fitToPage: true, fitToWidth: 1, fitToHeight: 0 };
    });
    return workbook;
}

export async function makeClassReportPdf(report) {
    const { jsPDF } = await import('jspdf');
    const pdf = new jsPDF({ orientation: 'landscape', unit: 'mm', format: 'a4' });
    let y = 14;
    const line = (text, size = 9) => {
        pdf.setFontSize(size);
        const lines = pdf.splitTextToSize(String(text), 273);
        for (const item of lines) {
            if (y > 192) { pdf.addPage(); y = 14; }
            pdf.text(item, 12, y); y += size * 0.45 + 1;
        }
    };
    line('DCS Attendance & DTR | Class Attendance Report', 15);
    line(reportFilterLabel(report));
    line(punctualityNote);
    line(reportSummary(report).map(([k, v]) => `${k}: ${v ?? '-'}`).join(' | '));
    for (const [title, rows] of [['Daily trend', report.trend], ['By faculty', report.faculty_breakdown], ['By subject', report.subject_breakdown]]) {
        line(title, 11);
        rows.forEach((r) => line(`${title === 'Daily trend' ? formatDate(r.label) : r.label} | Expected ${r.expected} | Ended ${r.ended} | Complete ${r.complete} | For review ${r.incomplete} | Absent ${r.missed} | Excluded ${r.excluded} | Rate ${r.completion_rate ?? '-'}% | On time ${r.on_time || 0} | Late ${r.late || 0} (${r.total_late_minutes || 0} min) | Undertime ${r.undertime || 0} (${r.total_undertime_minutes || 0} min)`));
    }
    const widths = [21, 34, 36, 23, 20, 34, 31, 31, 20, 23];
    const headers = ['Date', 'Faculty', 'Subject', 'Section / Mode', 'Status', 'Schedule', 'IN / OUT', 'Late / Undertime (min)', 'Excluded', 'Reason'];
    const header = () => {
        pdf.setFontSize(7); pdf.setFillColor(23, 84, 60); pdf.rect(12, y - 4, 273, 9, 'F'); pdf.setTextColor(255);
        let x = 12; headers.forEach((v, i) => { pdf.text(v, x + 1, y); x += widths[i]; }); pdf.setTextColor(0); y += 8;
    };
    const detailHeader = () => {
        pdf.setFontSize(9);
        pdf.text(`Class attendance | ${formatDate(report.filters.start_date)} - ${formatDate(report.filters.end_date)}`, 12, 10);
        y = 19; header();
    };
    pdf.addPage(); detailHeader();
    if (!report.rows.length) { pdf.setFontSize(9); pdf.text('No class sessions match the applied filters.', 12, y + 3); }
    report.rows.forEach((r) => {
        const values = [formatDate(r.date), r.faculty, r.subject || '-', `${r.section || '-'} / ${r.room || 'No room'} / ${r.class_mode || '-'}`, sessionIndicators(r).map((item) => item.label.replace(' ? ', ' ')).join('; '), `${r.scheduled_start} - ${r.scheduled_end}`, `${r.time_in || '-'} / ${r.time_out || '-'}`, `${r.late_minutes ?? '-'} / ${r.early_departure_minutes ?? '-'}`, r.exclusion ? 'Yes' : 'No', [r.school_attendance_warning ? 'No School IN' : '', r.exclusion || ''].filter(Boolean).join('; ') || '-'];
        const wrapped = values.map((v, i) => pdf.splitTextToSize(String(v), widths[i] - 2));
        const height = Math.max(...wrapped.map((v) => v.length)) * 3.5 + 3;
        if (y + height > 195) { pdf.addPage(); detailHeader(); }
        let x = 12; wrapped.forEach((v, i) => { pdf.text(v, x + 1, y); x += widths[i]; });
        y += height; pdf.setDrawColor(220); pdf.line(12, y - 3, 285, y - 3);
    });
    for (let i = 1; i <= pdf.getNumberOfPages(); i++) { pdf.setPage(i); pdf.setFontSize(8); pdf.text(`${i} / ${pdf.getNumberOfPages()}`, 280, 204, { align: 'right' }); }
    return pdf;
}

export async function exportClassReport(report, kind) {
    const filename = report.filters.month ? `CLASS_ATTENDANCE_${report.filters.year}_${String(report.filters.month).padStart(2, '0')}` : `CLASS_ATTENDANCE_${report.filters.start_date}_${report.filters.end_date}`;
    if (kind === 'pdf') { const pdf = await makeClassReportPdf(report); pdf.save(`${filename}.pdf`); return; }
    await downloadWorkbook(await makeClassReportWorkbook(report), `${filename}.xlsx`);
}

export function roomMonthlyFilename({ room, month, year }) {
    const roomCode = room.replace(/[^a-z\d-]+/gi, '_').toUpperCase();
    return `ROOM_${roomCode}_ATTENDANCE_${year}-${String(month).padStart(2, '0')}.xlsx`;
}

export async function exportRoomMonthlyReport(report) {
    await downloadWorkbook(await makeClassReportWorkbook(report, { roomMonthly: true }), roomMonthlyFilename(report.filters));
}

async function downloadWorkbook(workbook, filename) {
    const buffer = await workbook.xlsx.writeBuffer();
    const url = URL.createObjectURL(new Blob([buffer], { type: 'application/vnd.openxmlformats-officedocument.spreadsheetml.sheet' }));
    const anchor = document.createElement('a'); anchor.href = url; anchor.download = filename; anchor.click();
    setTimeout(() => URL.revokeObjectURL(url), 1000);
}
