import { useEffect, useMemo, useState } from 'react';
import axios from 'axios';
import CutoffPicker from './CutoffPicker';
import RoomAttendanceTimetable from './RoomAttendanceTimetable';
import SemesterPicker from './SemesterPicker';
import { sessionIndicators, sessionPage } from '../lib/classAnalytics';
import { cutoffPeriod } from '../lib/cutoff';
import { dateToday, formatDate, time12 } from '../lib/format';
import { filterRoomAttendance, roomAttendanceOptions } from '../lib/roomAttendanceFilters';

const unassignedRoom = 'unassigned';
const monthLabel = new Intl.DateTimeFormat('en-PH', { month: 'long', timeZone: 'UTC' });
const months = Array.from({ length: 12 }, (_, index) => monthLabel.format(new Date(Date.UTC(2000, index, 1))));
const roomFilterLabels = [
    ['date', 'Date', 'All dates'],
    ['faculty', 'Faculty', 'All faculty'],
    ['subject', 'Subject', 'All subjects'],
    ['section', 'Section', 'All sections'],
    ['status', 'Status', 'All statuses'],
];
const emptyRoomFilters = {};

export default function RoomAttendanceReport({ rows, weekRows, rooms, filters, moveWeek, onRoomChange, onWeekChange, onCutoffChange, onTermChange }) {
    const [view, setView] = useState('timetable');
    const [page, setPage] = useState(1);
    const [perPage, setPerPage] = useState(10);
    const [roomFilters, setRoomFilters] = useState(emptyRoomFilters);
    const [openControls, setOpenControls] = useState(null);
    const [period, setPeriod] = useState(() => {
        const [year, month] = dateToday().split('-').map(Number);
        return { year, month };
    });
    const [downloading, setDownloading] = useState(false);
    const [downloadError, setDownloadError] = useState('');
    const roomId = filters.room_schedule_room;
    const room = rooms.find((option) => String(option.id) === roomId);
    const roomLabel = roomId === unassignedRoom ? 'Room not assigned' : room?.code;
    const periodRows = useMemo(() => {
        if (!roomLabel) return [];
        if (view === 'timetable') return weekRows;
        return rows.filter((row) => roomId === unassignedRoom ? row.room_id == null : String(row.room_id) === roomId);
    }, [roomId, roomLabel, rows, view, weekRows]);
    const filterOptions = useMemo(() => roomAttendanceOptions(periodRows), [periodRows]);
    const activeFilters = useMemo(() => Object.fromEntries(Object.entries(roomFilters)
        .filter(([field, selected]) => filterOptions[field].some(([value]) => value === selected))), [filterOptions, roomFilters]);
    const filterCount = Object.keys(activeFilters).length;
    const hasFilters = filterCount > 0;
    const matchingRows = hasFilters ? filterRoomAttendance(periodRows, activeFilters) : periodRows;
    const details = sessionPage(matchingRows, page, perPage);

    useEffect(() => {
        setRoomFilters(emptyRoomFilters);
    }, [roomId, filters.term_id]);

    useEffect(() => {
        setRoomFilters((previous) => previous === roomFilters && Object.keys(activeFilters).length !== Object.keys(roomFilters).length
            ? activeFilters : previous);
    }, [activeFilters, roomFilters]);

    useEffect(() => {
        setPage(1);
    }, [roomId, filters.cutoff_start, filters.term_id, filters.employee_id, roomFilters, view]);

    const changeRoomFilter = (field, value) => {
        setRoomFilters((previous) => {
            const next = { ...previous };
            if (value) next[field] = value;
            else delete next[field];
            return next;
        });
    };

    const toggleControls = (controls) => setOpenControls((open) => open === controls ? null : controls);

    const downloadMonthly = async (event) => {
        event.preventDefault();
        if (!roomLabel || downloading) return;
        setDownloading(true);
        setDownloadError('');
        try {
            const { data } = await axios.get('/attendance/room-monthly-report', {
                params: { ...period, room_schedule_room: roomId, term_id: filters.term_id },
                headers: { Accept: 'application/json' },
            });
            const { exportRoomMonthlyReport } = await import('../lib/classReportExport');
            await exportRoomMonthlyReport(data);
        } catch {
            setDownloadError('Could not download the monthly Excel report. Please try again.');
        } finally {
            setDownloading(false);
        }
    };

    return <section className="panel attendance-room-sessions">
        <div className="panel-heading">
            <h2>Class Attendance by Room</h2>
            <div className="room-attendance-views" role="group" aria-label="Room attendance view">
                <button type="button" className="ui-secondary" aria-pressed={view === 'timetable'} onClick={() => setView('timetable')}>Weekly Timetable</button>
                <button type="button" className="ui-secondary" aria-pressed={view === 'table'} onClick={() => setView('table')}>Cutoff Table</button>
            </div>
        </div>
        <div className="list-filters attendance-room-filters">
            <label>Room
                <select value={roomLabel ? roomId : ''} onChange={(event) => onRoomChange(event.target.value)}>
                    <option value="">Select a room</option>
                    {rooms.map((option) => <option key={option.id} value={option.id}>{option.code}</option>)}
                    <option value={unassignedRoom}>Room not assigned</option>
                </select>
            </label>
            <SemesterPicker compact value={filters.term_id || 'all'} allValue="all" onChange={onTermChange} />
            <div className="attendance-room-toolbar-actions">
                <button type="button" className="ui-secondary" disabled={!roomLabel} aria-expanded={Boolean(roomLabel && openControls === 'filters')}
                    aria-controls="room-session-filters" onClick={() => toggleControls('filters')}>Filters{hasFilters ? ` (${filterCount})` : ''}</button>
                <button type="button" className="ui-secondary" disabled={!roomLabel} aria-expanded={Boolean(roomLabel && openControls === 'report')}
                    aria-controls="room-monthly-export" onClick={() => toggleControls('report')}>Monthly Report</button>
            </div>
        </div>
        <form id="room-monthly-export" className="list-filters attendance-room-controls" aria-label="Monthly room export"
            hidden={!roomLabel || openControls !== 'report'} onSubmit={downloadMonthly}>
            <label>Report month
                <select value={period.month} disabled={downloading} onChange={(event) => setPeriod({ ...period, month: Number(event.target.value) })}>
                    {months.map((month, index) => <option key={month} value={index + 1}>{month}</option>)}
                </select>
            </label>
            <label>Report year
                <input type="number" min="2000" max="2100" required value={period.year} disabled={downloading}
                    onChange={(event) => setPeriod({ ...period, year: event.target.value })} />
            </label>
            <button type="submit" disabled={!roomLabel || downloading}>{downloading ? 'Preparing Excel…' : 'Download Monthly Report'}</button>
        </form>
        {downloadError && <p className="field-error" role="alert">{downloadError}</p>}
        {!roomLabel && <p className="attendance-room-empty">Select a room to view its class attendance.</p>}
        <div id="room-session-filters" className="list-filters attendance-room-controls" role="group" aria-label="Filter room sessions"
            hidden={!roomLabel || openControls !== 'filters'}>
            {view === 'table' && <CutoffPicker value={filters.cutoff_start} termId={filters.term_id} onChange={onCutoffChange} />}
            {roomFilterLabels.map(([field, label, allLabel]) => <label key={field}>{label}
                <select value={activeFilters[field] || ''} disabled={!filterOptions[field].length}
                    onChange={(event) => changeRoomFilter(field, event.target.value)}>
                    <option value="">{allLabel}</option>
                    {filterOptions[field].map(([value, name]) => <option key={value} value={value}>{name}</option>)}
                </select>
            </label>)}
            <button type="button" className="ui-secondary" disabled={!hasFilters} onClick={() => setRoomFilters(emptyRoomFilters)}>Clear filters</button>
        </div>
        {roomLabel && view === 'timetable' && <RoomAttendanceTimetable
            roomLabel={roomLabel} rows={matchingRows} weekStart={filters.room_week_start} moveWeek={moveWeek} onWeekChange={onWeekChange}
            filtered={hasFilters}
        />}
        {roomLabel && view === 'table' && <>
            <div className="table-wrap attendance-room-table">
                <table>
                    <caption>{roomLabel} · {cutoffPeriod(filters.cutoff_start)?.label}</caption>
                    <thead><tr><th>Date</th><th>Faculty</th><th>Subject / Section</th><th>Schedule</th><th>IN / OUT</th><th>Status</th></tr></thead>
                    <tbody>
                        {details.rows.map((row) => <tr key={row.key}>
                            <td>{formatDate(row.date)}</td>
                            <td>{row.faculty}</td>
                            <td>{row.subject || '—'} / {row.section || '—'}</td>
                            <td>{time12(row.scheduled_start)} – {time12(row.scheduled_end)}</td>
                            <td className="attendance-room-times">
                                <span>IN {time12(row.time_in)}</span>
                                <span>OUT {time12(row.time_out)}</span>
                            </td>
                            <td>
                                <div className="session-status-list">
                                    {sessionIndicators(row).map(({ key, label }) => <span key={key} className={`session-status is-${key}`}>{label}</span>)}
                                </div>
                                {row.school_attendance_warning && <small className="school-warning">No School IN</small>}
                                {row.exclusion && <small>{row.exclusion}</small>}
                            </td>
                        </tr>)}
                        {!details.total && <tr><td colSpan={6}>{hasFilters ? 'No sessions match these filters.' : 'No class sessions for this room in this cutoff.'}</td></tr>}
                    </tbody>
                </table>
            </div>
            {details.total > 0 && <div className="attendance-room-table-controls">
                <span aria-live="polite">Showing {details.from}–{details.to} of {details.total} sessions</span>
                <label>Rows per page
                    <select value={perPage} onChange={(event) => { setPerPage(Number(event.target.value)); setPage(1); }}>
                        {[10, 25, 50].map((size) => <option key={size} value={size}>{size}</option>)}
                    </select>
                </label>
                {details.pages > 1 && <nav className="session-pagination" aria-label="Room report pages">
                    <button type="button" disabled={details.current === 1} onClick={() => setPage(details.current - 1)}>Previous</button>
                    <span>Page {details.current} of {details.pages}</span>
                    <button type="button" disabled={details.current === details.pages} onClick={() => setPage(details.current + 1)}>Next</button>
                </nav>}
            </div>}
        </>}
    </section>;
}
