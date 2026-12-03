import test from 'node:test';
import assert from 'node:assert/strict';
import { readFile } from 'node:fs/promises';
import ExcelJS from 'exceljs';
import { makeClassReportPdf, makeClassReportWorkbook, reportValues, roomMonthlyFilename } from '../../resources/js/lib/classReportExport.js';
import { makeMonthlyRoomPdf } from '../../resources/js/lib/monthlyRoomPdf.js';

export function reportFixture(count = 80, long = false) {
    const summary = { expected: count, ended: count, complete: count, incomplete: 0, missed: 0, excluded: 0, completion_rate: count ? 100 : null, on_time: 0, late: count, undertime: count, total_late_minutes: count * 5, total_undertime_minutes: count * 10 };
    const breakdown = [{ label: long ? 'Faculty name with many components '.repeat(8) : 'Dela Cruz, Juan', ...summary }];
    return {
        filters: { start_date: '2026-10-01', end_date: '2026-10-15', employee_id: 123, subject: 'DCIT 21', section: 'BSIT 1A', class_mode: 'lecture' },
        summary, trend: [{ label: '2026-10-05', ...summary }], faculty_breakdown: breakdown, subject_breakdown: [{ label: 'DCIT 21', ...summary }],
        rows: Array.from({ length: count }, (_, i) => ({ key: String(i), date: '2026-10-05', faculty: breakdown[0].label,
            subject: long ? 'Historical subject title '.repeat(10) : 'DCIT 21', section: 'BSIT 1A', class_mode: 'lecture',
            scheduled_start: '08:00:00', scheduled_end: '10:00:00', time_in: '08:05:00', time_out: '09:50:00',
            late_minutes: 5, early_departure_minutes: 10, status: 'complete', ended: true, exclusion: null })),
    };
}

test('Excel report preserves applied filters, all rows, summaries, and breakdowns after reopening', async () => {
    const report = reportFixture();
    const workbook = await makeClassReportWorkbook(report);
    const reopened = new ExcelJS.Workbook();
    await reopened.xlsx.load(await workbook.xlsx.writeBuffer());
    assert.equal(reopened.worksheets.length, 5);
    assert.equal(reopened.getWorksheet('Sessions').rowCount, report.rows.length + 1);
    assert.deepEqual(reopened.getWorksheet('Sessions').getRow(2).values.slice(1), reportValues(report.rows[0]));
    assert.equal(reopened.getWorksheet('Summary').getCell('B5').value, report.summary.expected);
    assert.equal(reopened.getWorksheet('Summary').getCell('B11').value, report.summary.completion_rate);
    assert.equal(reopened.getWorksheet('Summary').getCell('A8').value, 'For review');
    assert.equal(reopened.getWorksheet('Summary').getCell('A9').value, 'Absent');
    assert.equal(reopened.getWorksheet('By Faculty').getCell('E1').value, 'For review');
    assert.match(reopened.getWorksheet('Summary').getCell('A2').value, /subject: DCIT 21/);
    assert.equal(reopened.getWorksheet('By Faculty').getCell('D2').value, report.summary.complete);
    assert.equal(reopened.getWorksheet('Sessions').getCell('K2').type, ExcelJS.ValueType.Number);
    assert.equal(reopened.getWorksheet('Summary').getCell('B13').value, 80);
    assert.equal(reopened.getWorksheet('Summary').getCell('B15').value, 400);
    assert.equal(reopened.getWorksheet('By Faculty').getCell('J2').value, 80);
    assert.equal(reopened.getWorksheet('By Faculty').getCell('M2').value, 800);
    assert.equal(reopened.getWorksheet('Sessions').getCell('L1').value, 'Undertime (min)');
    assert.match(reopened.getWorksheet('Sessions').getCell('M2').value, /Late.*Undertime/);
});

test('PDF paginates all details and repeats column headings on later pages', async () => {
    const report = reportFixture();
    const pdf = await makeClassReportPdf(report);
    assert.ok(pdf.getNumberOfPages() > 3);
    const text = pdf.output();
    assert.equal((text.match(/08:05:00/g) || []).length, report.rows.length);
    assert.match(text, /Expected sessions: 80/);
    assert.match(text, /subject: DCIT 21/);
    assert.match(text, /Late classes: 80/);
    assert.match(text, /Total undertime minutes: 800/);
    assert.ok((text.match(/Scheduled|Schedule/g) || []).length > 2);
});

test('monthly room Excel uses exactly six session columns, with dates and statuses in Remarks', async () => {
    const report = reportFixture(1);
    report.filters = { year: 2026, month: 10, start_date: '2026-10-01', end_date: '2026-10-31', room: 'A-304', semester: 'First Semester' };
    const original = report.rows[0];
    report.rows.push({ ...original, date: '2026-10-12', status: 'missed', time_in: null, time_out: null });
    const workbook = await makeClassReportWorkbook(report, { roomMonthly: true });
    const reopened = new ExcelJS.Workbook();
    await reopened.xlsx.load(await workbook.xlsx.writeBuffer());
    assert.deepEqual(reopened.worksheets.map(({ name }) => name), ['Sessions', 'Summary']);
    const summary = reopened.getWorksheet('Summary');
    assert.equal(summary.getCell('A4').value, 'Semester: First Semester');
    assert.equal(summary.getCell('B16').value, 5);
    const sessions = reopened.getWorksheet('Sessions');
    for (const sheet of [summary, sessions]) {
        assert.equal(sheet.getCell('A1').value, 'DCS Attendance — Monthly Room Attendance');
        assert.equal(sheet.getCell('A2').value, 'Room: A-304');
        assert.match(sheet.getCell('A3').value, /^Date Covered: Oct 1\s*–\s*31, 2026$/);
        assert.ok(!sheet.getSheetValues().flat().some((value) => typeof value === 'string' && value.includes('Class grace periods')));
    }
    assert.deepEqual(sessions.getRow(4).values.slice(1), ['Faculty Name', 'Subject', 'Section', 'IN', 'OUT', 'Remarks']);
    assert.equal(sessions.autoFilter, 'A4:F6');
    assert.equal(sessions.views[0].ySplit, 4);
    assert.equal(sessions.getCell('D5').value.toISOString().slice(11, 19), '08:05:00');
    assert.equal(sessions.getCell('E5').value.toISOString().slice(11, 19), '09:50:00');
    assert.equal(sessions.getCell('D5').numFmt, 'h:mm AM/PM');
    assert.match(sessions.getCell('F5').value, /^2026-10-05.*Late.*Undertime/);
    assert.equal(sessions.getCell('F5').fill.type, 'gradient');
    assert.equal(sessions.getCell('D6').value, null);
    assert.match(sessions.getCell('F6').value, /^2026-10-12.*Absent/);
    assert.equal(sessions.getCell('F6').fill.fgColor.argb, 'FFFFF0F0');
    assert.equal(roomMonthlyFilename(report.filters), 'ROOM_A-304_ATTENDANCE_2026-10.xlsx');

    const empty = await makeClassReportWorkbook({ ...reportFixture(0), filters: report.filters }, { roomMonthly: true });
    assert.equal(empty.getWorksheet('Sessions').rowCount, 4);
    assert.equal(empty.getWorksheet('Summary').getCell('B6').value, 0);
});

test('empty and long reports export without inventing session rows', async () => {
    for (const report of [reportFixture(0), reportFixture(2, true)]) {
        const pdf = await makeClassReportPdf(report);
        const workbook = await makeClassReportWorkbook(report);
        assert.ok(pdf.getNumberOfPages() >= 2);
        assert.equal(workbook.getWorksheet('Sessions').rowCount, report.rows.length + 1);
    }
});

test('monthly room PDF repeats the CvSU letterhead and report columns across all pages', async () => {
    const logo = await readFile(new URL('../../public/images/cvsu-routing-report-logo.jpg', import.meta.url));
    const report = reportFixture(80);
    report.filters = { room: 'A-304', start_date: '2026-10-01', end_date: '2026-10-31', semester: 'First Semester · 2026-2027' };
    report.rows.forEach((row, index) => { row.subject = `SUB${String(index).padStart(3, '0')}`; });
    const pdf = await makeMonthlyRoomPdf(report, logo);
    const text = pdf.output();
    const pages = pdf.getNumberOfPages();
    assert.ok(pages > 1);
    assert.ok(Math.abs(pdf.internal.pageSize.getWidth() - 210) < 0.1);
    for (const label of ['Republic of the Philippines', 'CAVITE STATE UNIVERSITY', 'Imus City Campus', 'Department of Computer Studies',
        'Room: A-304', '10/01/2026', '10/31/2026', 'First Semester - 2026-2027', 'Faculty Name', 'Remarks']) {
        assert.equal(text.split(label).length - 1, pages, label);
    }
    assert.equal(new Set(text.match(/SUB\d{3}/g)).size, report.rows.length);
    assert.match(text, /08:05 AM/);
    assert.match(text, /09:50 AM/);
    assert.match(text, /Late.*5 min/);
    assert.doesNotMatch(text, /Routing Slip|Correct OUT|Resolve conflict/i);

    const empty = await makeMonthlyRoomPdf({ ...report, rows: [] }, logo);
    assert.equal(empty.getNumberOfPages(), 1);
    assert.match(empty.output(), /No class sessions for this room and month/);
});
