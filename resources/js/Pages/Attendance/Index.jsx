import { Link, router, useForm, usePage } from '@inertiajs/react';
import { useEffect, useState } from 'react';
import AppLayout from '../../Layouts/AppLayout';
import SemesterPicker from '../../components/SemesterPicker';
import CutoffPicker from '../../components/CutoffPicker';
import AttendanceStatus, { AttendanceStatusFilter } from '../../components/AttendanceStatus';
import AttendancePagination from '../../components/AttendancePagination';
import WeeklyClassAttendance from '../../components/WeeklyClassAttendance';
import { sessionIndicators, sessionPage } from '../../lib/classAnalytics';
import { fullName, time12, formatDate } from '../../lib/format';

const moveWeek = (value, days) => { const d = new Date(`${value}T00:00:00`); d.setDate(d.getDate() + days); return `${d.getFullYear()}-${String(d.getMonth() + 1).padStart(2, '0')}-${String(d.getDate()).padStart(2, '0')}`; };

export default function AttendanceIndex({ employees, logs, filters, rooms = [], weekly = { rows: [] }, weeklyFacultyRequired = false, classReport = null }) {
    const admin = usePage().props.auth.user.role === 'admin';
    const [correcting, setCorrecting] = useState(null);
    const [resolving, setResolving] = useState(null);
    const [sessionRoomId, setSessionRoomId] = useState(() => String(rooms[0]?.id || ''));
    const [sessionPageNumber, setSessionPageNumber] = useState(1);
    const [sessionPerPage, setSessionPerPage] = useState(10);
    const correction = useForm({ time_out: '', reason: '' });
    const conflict = useForm({ valid_attendance_log_id: '', reason: '' });
    const reload = (values) => router.get('/attendance', { ...filters, ...values, page: 1 }, { preserveScroll: true });
    const openCorrection = (record) => { correction.reset(); correction.clearErrors(); setCorrecting(record); };
    const closeCorrection = () => { if (!correction.processing) { correction.reset(); correction.clearErrors(); setCorrecting(null); } };
    const saveCorrection = () => correction.put(`/attendance/${correcting.id}/correction`, { preserveScroll: true, onSuccess: closeCorrection });
    const openResolution = (record) => {
        conflict.reset(); conflict.clearErrors();
        conflict.setData({ valid_attendance_log_id: record.room_conflicts?.[0]?.id || '', reason: '' });
        setResolving(record);
    };
    const closeResolution = () => { if (!conflict.processing) { conflict.reset(); conflict.clearErrors(); setResolving(null); } };
    const saveResolution = () => conflict.put(`/attendance/${resolving.id}/resolve-room-conflict`, { preserveScroll: true, onSuccess: closeResolution });
    useEffect(() => {
        if (correcting) document.querySelector('.correction-panel')?.scrollIntoView({ behavior: 'smooth', block: 'center' });
    }, [correcting]);
    useEffect(() => {
        if (resolving) document.querySelector('.conflict-resolution-panel')?.scrollIntoView({ behavior: 'smooth', block: 'center' });
    }, [resolving]);
    useEffect(() => {
        setSessionRoomId(String(rooms[0]?.id || ''));
        setSessionPageNumber(1);
    }, [filters.cutoff_start, filters.employee_id, rooms]);
    const selectedSessionRoom = rooms.find((room) => String(room.id) === sessionRoomId);
    const sessionRoomRows = (classReport?.rows || []).filter((row) => sessionRoomId === '__unassigned'
        ? !row.room_id
        : String(row.room_id ?? '') === sessionRoomId);
    const sessionDetails = sessionPage(sessionRoomRows, sessionPageNumber, sessionPerPage);
    const absentFacultyGroups = [...(classReport?.absent_faculty || []).reduce((groups, row) => {
        const key = String(row.employee_id ?? row.faculty);
        if (!groups.has(key)) groups.set(key, { employeeId: row.employee_id, faculty: row.faculty, sessions: [] });
        groups.get(key).sessions.push(row);
        return groups;
    }, new Map()).values()];
    return <AppLayout title="Class Attendance" subtitle="Room-based classroom monitoring. Class taps remain separate from the DTR.">
        <WeeklyClassAttendance rows={weekly.rows} weekStart={filters.week_start} moveWeek={moveWeek} onWeekChange={(week_start) => reload({ week_start })} admin={admin} employees={employees} selectedEmployeeId={filters.employee_id} onFacultySelect={(employee_id) => reload({ employee_id })} facultySelectionRequired={weeklyFacultyRequired} onCorrect={openCorrection} />
        <section className="panel">
            <div className="panel-heading"><h2>Class attendance records</h2>{admin && <Link href="/class-reports">Reports &amp; analytics</Link>}</div>
            <div className="list-filters"><SemesterPicker compact value={filters.term_id} /><CutoffPicker termId={filters.term_id} value={filters.cutoff_start} onChange={(p) => reload({ cutoff_start: p.start })} /><label>Room<select value={filters.room_id || ''} onChange={(e) => reload({ room_id: e.target.value })}><option value="">All rooms</option>{rooms.map((room) => <option key={room.id} value={room.id}>{room.code}</option>)}</select></label><AttendanceStatusFilter value={filters.status} onChange={(status) => reload({ status })} /></div>
            <div className="table-wrap"><table><thead><tr><th>Date</th><th>Faculty</th><th>Subject / Section</th><th>Room</th><th>Schedule</th><th>IN</th><th>OUT</th><th>Status</th>{admin && <th>Action</th>}</tr></thead><tbody>{logs.data.length ? logs.data.map((log) => <tr key={log.id}><td>{formatDate(log.attendance_date)}</td><td>{fullName(log.employee)}</td><td>{log.subject} / {log.section}</td><td>{log.room_code || 'Not assigned'}</td><td>{time12(log.scheduled_start)} – {time12(log.scheduled_end)}</td><td>{time12(log.time_in)}</td><td>{time12(log.time_out)}</td><td><AttendanceStatus record={log} />{log.school_attendance_warning && <small className="school-warning">No School IN</small>}</td>{admin && <td className="attendance-actions">{log.has_record && log.time_in && !log.time_out && <button onClick={() => openCorrection(log)}>Correct OUT</button>}{log.room_conflicts?.length > 0 && <button className="ui-warning" onClick={() => openResolution(log)}>Resolve conflict</button>}</td>}</tr>) : <tr><td colSpan={admin ? 9 : 8}>No class attendance in this cutoff.</td></tr>}</tbody></table></div>
            <AttendancePagination records={logs} perPage={filters.per_page} onPerPage={(per_page) => reload({ per_page })} label="Class attendance pages" />
        </section>
        {admin && classReport && <>
            <section className="panel attendance-room-sessions">
                <div className="panel-heading"><div><h2>Class sessions by room</h2><p>Select one room to view its class sessions for this cutoff.</p></div><label>Room to view<select value={sessionRoomId} onChange={(e) => { setSessionRoomId(e.target.value); setSessionPageNumber(1); }}><option value="">Select a room</option>{rooms.map((room) => <option key={room.id} value={room.id}>{room.code}</option>)}<option value="__unassigned">Room not assigned</option></select></label></div>
                <div className="attendance-room-table-controls"><span>{sessionDetails.from}–{sessionDetails.to} of {sessionDetails.total} sessions</span><label>Rows per page<select value={sessionPerPage} onChange={(e) => { setSessionPerPage(Number(e.target.value)); setSessionPageNumber(1); }}>{[10, 25, 50].map((count) => <option key={count} value={count}>{count}</option>)}</select></label></div>
                {sessionRoomId ? <div className="table-wrap attendance-room-table"><table><caption>{selectedSessionRoom?.code || (sessionRoomId === '__unassigned' ? 'Room not assigned' : 'Selected room')}</caption><thead><tr><th>Date</th><th>Faculty</th><th>Subject / Section</th><th>Mode</th><th>Schedule</th><th>IN</th><th>OUT</th><th>Late (min)</th><th>Undertime (min)</th><th>Remark / Status</th></tr></thead><tbody>{sessionDetails.rows.length ? sessionDetails.rows.map((row) => <tr key={row.key}><td>{formatDate(row.date)}</td><td>{row.faculty}</td><td>{row.subject || '—'} / {row.section || '—'}</td><td>{row.class_mode || '—'}</td><td>{time12(row.scheduled_start)} – {time12(row.scheduled_end)}</td><td>{time12(row.time_in)}</td><td>{time12(row.time_out)}</td><td>{row.late_minutes ?? '—'}</td><td>{row.early_departure_minutes ?? '—'}</td><td><div className="session-status-list">{sessionIndicators(row).map((indicator) => <span className={`session-status is-${indicator.key}`} key={indicator.key}>{indicator.label}</span>)}</div>{row.school_attendance_warning && <small className="school-warning">No School IN</small>}{row.exclusion && <small>{row.exclusion}</small>}</td></tr>) : <tr><td colSpan={10}>{sessionRoomId ? 'No class sessions for this room in this cutoff.' : 'Select a room to view its class sessions.'}</td></tr>}</tbody></table></div> : <p className="report-empty">Select a room to view its class sessions.</p>}
                {sessionDetails.pages > 1 && <nav className="session-pagination" aria-label="Room session pages"><button disabled={sessionDetails.current === 1} onClick={() => setSessionPageNumber(sessionDetails.current - 1)}>Previous</button><span>Page {sessionDetails.current} of {sessionDetails.pages}</span><button disabled={sessionDetails.current === sessionDetails.pages} onClick={() => setSessionPageNumber(sessionDetails.current + 1)}>Next</button></nav>}
            </section>
            <section className="panel report-absent-panel">
                <div className="panel-heading"><div><h2>Faculty not attending class</h2><p>Ended eligible sessions with no class IN/OUT record. Expand a faculty member to see the missed sessions.</p></div><strong>{absentFacultyGroups.length} faculty</strong></div>
                <div className="table-wrap"><table><thead><tr><th>Faculty</th><th>Missed classes</th><th>Session details</th></tr></thead><tbody>{absentFacultyGroups.length ? absentFacultyGroups.map((group) => <tr key={`absent-${group.employeeId ?? group.faculty}`}><td>{group.faculty}</td><td>{group.sessions.length}</td><td><details className="absent-session-details"><summary>View sessions</summary><ul>{group.sessions.map((row) => <li key={row.key}>{formatDate(row.date)} · {row.subject || '—'} / {row.section || '—'} · {row.room || 'Not assigned'} · {time12(row.scheduled_start)}–{time12(row.scheduled_end)}</li>)}</ul></details></td></tr>) : <tr><td colSpan={3}>No absent faculty in this cutoff.</td></tr>}</tbody></table></div>
            </section>
        </>}
        {correcting && <section className="panel correction-panel"><div className="panel-heading"><h2>Correct missing class OUT</h2><button className="ui-secondary" onClick={closeCorrection}>Cancel</button></div><p>{correcting.employee_name || fullName(correcting.employee)} · {correcting.subject} · {correcting.room_code}</p><div className="compact-form-row"><label>Actual OUT<input type="time" value={correction.data.time_out} onChange={(e) => correction.setData('time_out', e.target.value)} /></label><label>Valid reason<textarea value={correction.data.reason} onChange={(e) => correction.setData('reason', e.target.value)} maxLength="1000" /></label><button disabled={correction.processing || !correction.data.time_out || correction.data.reason.length < 5} onClick={saveCorrection}>Save correction</button></div>{Object.values(correction.errors).map((error) => <p className="field-error" key={error}>{error}</p>)}</section>}
        {resolving && <section className="panel conflict-resolution-panel"><div className="panel-heading"><h2>Resolve room conflict</h2><button className="ui-secondary" onClick={closeResolution}>Cancel</button></div><p>Select the valid attendance record to keep. The selected row above will be marked voided and preserved only in the audit trail.</p><div className="compact-form-row conflict-resolution-row"><label>Valid record<select value={conflict.data.valid_attendance_log_id} onChange={(e) => conflict.setData('valid_attendance_log_id', e.target.value)}><option value="">Select valid attendance</option>{resolving.room_conflicts.map((item) => <option value={item.id} key={item.id}>{item.faculty} · {item.subject} / {item.section} · IN {time12(item.time_in)}{item.time_out ? ` · OUT ${time12(item.time_out)}` : ''}</option>)}</select></label><label>Resolution reason<textarea value={conflict.data.reason} onChange={(e) => conflict.setData('reason', e.target.value)} maxLength="1000" placeholder="Explain why this duplicate attendance is invalid" /></label><button className="ui-danger" disabled={conflict.processing || !conflict.data.valid_attendance_log_id || conflict.data.reason.length < 5} onClick={saveResolution}>Void duplicate</button></div>{Object.values(conflict.errors).map((error) => <p className="field-error" key={error}>{error}</p>)}</section>}
    </AppLayout>;

    /* Previous compact layout retained below only as source context. */
    return <AppLayout title="Class Attendance" subtitle="Room-based classroom monitoring. Class taps remain separate from the DTR.">
        <WeeklyClassAttendance rows={weekly.rows} weekStart={filters.week_start} moveWeek={moveWeek} onWeekChange={(week_start) => reload({ week_start })} admin={admin} employees={employees} selectedEmployeeId={filters.employee_id} onFacultySelect={(employee_id) => reload({ employee_id })} facultySelectionRequired={weeklyFacultyRequired} onCorrect={openCorrection} />
        <section className="panel"><div className="panel-heading"><h2>Class attendance records</h2>{admin && <Link href="/class-reports">Reports &amp; analytics</Link>}</div><div className="list-filters"><SemesterPicker compact value={filters.term_id} /><CutoffPicker termId={filters.term_id} value={filters.cutoff_start} onChange={(p) => reload({ cutoff_start: p.start })} /><label>Room<select value={filters.room_id || ''} onChange={(e) => reload({ room_id: e.target.value })}><option value="">All rooms</option>{rooms.map((room) => <option key={room.id} value={room.id}>{room.code}</option>)}</select></label><AttendanceStatusFilter value={filters.status} onChange={(status) => reload({ status })} /></div><div className="table-wrap"><table><thead><tr><th>Date</th><th>Faculty</th><th>Subject / Section</th><th>Room</th><th>Schedule</th><th>IN</th><th>OUT</th><th>Status</th>{admin && <th>Action</th>}</tr></thead><tbody>{logs.data.length ? logs.data.map((l) => <tr key={l.id}><td>{formatDate(l.attendance_date)}</td><td>{fullName(l.employee)}</td><td>{l.subject} / {l.section}</td><td>{l.room_code || 'Not assigned'}</td><td>{time12(l.scheduled_start)} – {time12(l.scheduled_end)}</td><td>{time12(l.time_in)}</td><td>{time12(l.time_out)}</td><td><AttendanceStatus record={l} />{l.school_attendance_warning && <small className="school-warning">No School IN</small>}</td>{admin && <td>{l.has_record && l.time_in && !l.time_out && <button onClick={() => { setCorrecting(l); correction.setData({ time_out: '', reason: '' }); }}>Correct OUT</button>}</td>}</tr>) : <tr><td colSpan={admin ? 9 : 8}>No class attendance in this cutoff.</td></tr>}</tbody></table></div><AttendancePagination records={logs} perPage={filters.per_page} onPerPage={(per_page) => reload({ per_page })} label="Class attendance pages" /></section>
        {correcting && <section className="panel correction-panel"><div className="panel-heading"><h2>Correct missing class OUT</h2><button className="ui-secondary" onClick={() => setCorrecting(null)}>Cancel</button></div><p>{correcting.employee_name || fullName(correcting.employee)} · {correcting.subject} · {correcting.room_code}</p><div className="compact-form-row"><label>Actual OUT<input type="time" value={correction.data.time_out} onChange={(e) => correction.setData('time_out', e.target.value)} /></label><label>Valid reason<textarea value={correction.data.reason} onChange={(e) => correction.setData('reason', e.target.value)} maxLength="1000" /></label><button disabled={correction.processing || !correction.data.time_out || correction.data.reason.length < 5} onClick={saveCorrection}>Save correction</button></div>{Object.values(correction.errors).map((error) => <p className="field-error" key={error}>{error}</p>)}</section>}
    </AppLayout>;
}
