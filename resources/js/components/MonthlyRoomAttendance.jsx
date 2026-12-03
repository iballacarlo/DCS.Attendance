import { useEffect, useState } from 'react';
import { Link } from '@inertiajs/react';
import axios from 'axios';
import YearFilterInput from './YearFilterInput';
import { sessionIndicators, sessionPage } from '../lib/classAnalytics';
import { cutoffMonths } from '../lib/cutoff';
import { filenamePart, openPdfPrintWindow, sendPdfToPrint } from '../lib/documents';
import { dateToday } from '../lib/format';
import {
    monthlyRoomCells, monthlyRoomColumns,
    monthlyRoomPeriod, monthlyRoomTitle, noMonthlyRoomSessions,
} from '../lib/monthlyRoomReport';

export default function MonthlyRoomAttendance({ roomId, termId, revision, onCorrect, onResolve }) {
    const [period, setPeriod] = useState(() => {
        const [year, month] = dateToday().split('-').map(Number);
        return { year, month };
    });
    const [attempt, setAttempt] = useState(0);
    const [result, setResult] = useState(null);
    const [pagination, setPagination] = useState(null);
    const [exporting, setExporting] = useState(false);
    const [exportError, setExportError] = useState(null);
    const scope = [roomId, termId, period.month, period.year].join(':');
    const requestKey = `${scope}:${revision}:${attempt}`;
    const report = result?.key === requestKey ? result.report : null;
    const failed = result?.key === requestKey && result.error;
    const details = sessionPage(report?.rows || [], pagination?.scope === scope ? pagination.page : 1, 25);

    useEffect(() => {
        if (!roomId) return;
        const controller = new AbortController();
        axios.get('/attendance/room-monthly-report', {
            params: { room_schedule_room: roomId, term_id: termId, ...period },
            headers: { Accept: 'application/json' },
            signal: controller.signal,
        }).then(({ data }) => {
            if (!controller.signal.aborted) setResult({ key: requestKey, report: data });
        }).catch(() => {
            if (!controller.signal.aborted) setResult({ key: requestKey, error: true });
        });
        return () => controller.abort();
    }, [roomId, termId, period, requestKey]);

    const exportPdf = async (print) => {
        if (!report || exporting) return;
        const popup = print ? openPdfPrintWindow() : null;
        setExportError(null);
        if (print && !popup) {
            setExportError({ scope, message: 'Allow pop-ups for this page to print the report.' });
            return;
        }
        setExporting(true);
        try {
            const { makeMonthlyRoomPdf } = await import('../lib/monthlyRoomPdf');
            const pdf = await makeMonthlyRoomPdf(report);
            if (popup) sendPdfToPrint(pdf, popup);
            else pdf.save(`MONTHLY_ROOM_ATTENDANCE_${filenamePart(report.filters.room)}_${period.year}-${String(period.month).padStart(2, '0')}.pdf`);
        } catch {
            popup?.close();
            setExportError({ scope, message: 'Could not prepare the PDF. Please try again.' });
        } finally {
            setExporting(false);
        }
    };

    return <section className="panel monthly-room-report" aria-labelledby="monthly-room-report-title">
        <div className="panel-heading"><h2 id="monthly-room-report-title">{monthlyRoomTitle}</h2></div>
        <div className="list-filters attendance-room-filters" role="group" aria-label="Monthly report period">
            <label>Month<select value={period.month} onChange={(event) => setPeriod({ ...period, month: Number(event.target.value) })}>
                {cutoffMonths.map((month, index) => <option key={month} value={index + 1}>{month}</option>)}
            </select></label>
            <label>Year<YearFilterInput value={String(period.year)} onYearChange={(year) => setPeriod({ ...period, year: Number(year) })} /></label>
            <div className="attendance-room-toolbar-actions">
                <button type="button" className="ui-secondary" disabled={!report || exporting} onClick={() => exportPdf(true)}>Print</button>
                <button type="button" disabled={!report || exporting} onClick={() => exportPdf(false)}>Download PDF</button>
            </div>
            <Link href="/class-reports">Reports &amp; analytics</Link>
        </div>
        {exportError?.scope === scope && <p className="field-error" role="alert">{exportError.message}</p>}
        {!roomId && <p className="attendance-room-empty">Select a room in Class Attendance by Room to view its monthly report.</p>}
        {roomId && !report && !failed && <p className="attendance-room-empty" role="status">Loading monthly room report…</p>}
        {failed && <div>
            <p className="field-error" role="alert">Could not load the monthly room report.</p>
            <button type="button" className="ui-secondary" onClick={() => setAttempt((previous) => previous + 1)}>Try again</button>
        </div>}
        {report && <>
            <dl className="monthly-room-metadata">
                <div><dt>Room</dt><dd>{report.filters.room}</dd></div>
                <div><dt>Date Covered</dt><dd>{monthlyRoomPeriod(report.filters)}</dd></div>
                <div><dt>Semester</dt><dd>{report.filters.semester}</dd></div>
            </dl>
            <div className="table-wrap attendance-room-table">
                <table aria-labelledby="monthly-room-report-title">
                    <thead><tr>{[...monthlyRoomColumns, 'Actions'].map((column) => <th key={column} scope="col">{column}</th>)}</tr></thead>
                    <tbody>
                        {details.rows.map((row) => <tr key={row.key}>
                            {monthlyRoomCells(row).slice(0, -1).map((value, index) => <td key={monthlyRoomColumns[index]}>{value}</td>)}
                            <td>
                                <div className="session-status-list">
                                    {sessionIndicators(row).map(({ key, label }) => <span key={key} className={`session-status is-${key}`}>{label}</span>)}
                                </div>
                                {row.school_attendance_warning && <small className="school-warning">No School IN</small>}
                                {row.exclusion && <small>{row.exclusion}</small>}
                            </td>
                            <td className="attendance-actions">
                                {row.can_correct_out && <button type="button" onClick={() => onCorrect(row)}>Correct OUT</button>}
                                {!!row.room_conflicts?.length && <button type="button" className="ui-warning" onClick={() => onResolve(row)}>Resolve conflict</button>}
                            </td>
                        </tr>)}
                        {!details.total && <tr><td colSpan={monthlyRoomColumns.length + 1}>{noMonthlyRoomSessions}</td></tr>}
                    </tbody>
                </table>
            </div>
            {details.pages > 1 && <div className="attendance-room-table-controls">
                <span aria-live="polite">Showing {details.from}–{details.to} of {details.total} sessions</span>
                <nav className="session-pagination" aria-label="Monthly room report pages">
                    <button type="button" disabled={details.current === 1} onClick={() => setPagination({ scope, page: details.current - 1 })}>Previous</button>
                    <span>Page {details.current} of {details.pages}</span>
                    <button type="button" disabled={details.current === details.pages} onClick={() => setPagination({ scope, page: details.current + 1 })}>Next</button>
                </nav>
            </div>}
        </>}
    </section>;
}
