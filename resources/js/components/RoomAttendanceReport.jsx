import { useEffect, useState } from 'react';
import CutoffPicker from './CutoffPicker';
import RoomAttendanceTimetable from './RoomAttendanceTimetable';
import SemesterPicker from './SemesterPicker';
import { sessionIndicators, sessionPage } from '../lib/classAnalytics';
import { formatDate, time12 } from '../lib/format';

const unassignedRoom = 'unassigned';

export default function RoomAttendanceReport({ rows, weekRows, rooms, filters, moveWeek, onRoomChange, onWeekChange, onCutoffChange, onTermChange }) {
    const [view, setView] = useState('timetable');
    const [page, setPage] = useState(1);
    const [perPage, setPerPage] = useState(10);
    const roomId = filters.room_schedule_room;
    const room = rooms.find((option) => String(option.id) === roomId);
    const roomLabel = roomId === unassignedRoom ? 'Room not assigned' : room?.code;
    const roomRows = roomLabel ? rows.filter((row) => roomId === unassignedRoom
        ? row.room_id == null
        : String(row.room_id) === roomId) : [];
    const details = sessionPage(roomRows, page, perPage);

    useEffect(() => {
        setPage(1);
    }, [roomId, filters.cutoff_start, filters.term_id, filters.employee_id]);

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
            <SemesterPicker compact value={filters.term_id} onChange={onTermChange} />
            {view === 'table' && <CutoffPicker value={filters.cutoff_start} termId={filters.term_id} onChange={onCutoffChange} />}
        </div>
        {!roomLabel && <p className="attendance-room-empty">Select a room to view its class attendance.</p>}
        {roomLabel && view === 'timetable' && <RoomAttendanceTimetable
            roomLabel={roomLabel} rows={weekRows} weekStart={filters.room_week_start} moveWeek={moveWeek} onWeekChange={onWeekChange}
        />}
        {roomLabel && view === 'table' && <>
            <div className="table-wrap attendance-room-table">
                <table>
                    <caption>{roomLabel}</caption>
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
                        {!details.total && <tr><td colSpan={6}>No class sessions for this room in this cutoff.</td></tr>}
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
