import { Link, router, useForm, usePage } from '@inertiajs/react';
import { useEffect, useState } from 'react';
import AppLayout from '../../Layouts/AppLayout';
import SemesterPicker from '../../components/SemesterPicker';
import CutoffPicker from '../../components/CutoffPicker';
import AttendanceStatus, { AttendanceStatusFilter } from '../../components/AttendanceStatus';
import AttendancePagination from '../../components/AttendancePagination';
import WeeklyClassAttendance from '../../components/WeeklyClassAttendance';
import RoomAttendanceReport from '../../components/RoomAttendanceReport';
import { constrainCutoff } from '../../lib/cutoff';
import { fullName, time12, formatDate } from '../../lib/format';

const moveWeek = (value, days) => { const d = new Date(`${value}T00:00:00`); d.setDate(d.getDate() + days); return `${d.getFullYear()}-${String(d.getMonth() + 1).padStart(2, '0')}-${String(d.getDate()).padStart(2, '0')}`; };

export default function AttendanceIndex({ employees, logs, filters, rooms = [], weekly = { rows: [] }, weeklyFacultyRequired = false, classReport = null, roomWeekRows = [] }) {
    const { auth, semesterOptions = [] } = usePage().props;
    const admin = auth.user.role === 'admin';
    const [correcting, setCorrecting] = useState(null);
    const [resolving, setResolving] = useState(null);
    const [recordsOpen, setRecordsOpen] = useState(filters.status === 'for_review');
    const correction = useForm({ time_out: '', reason: '' });
    const conflict = useForm({ valid_attendance_log_id: '', reason: '' });
    const reload = (values) => router.get('/attendance', { ...filters, ...values, page: 1 }, {
        preserveScroll: true,
        preserveState: admin,
    });
    const changeCutoff = ({ start }) => reload({ cutoff_start: start });
    const changeTerm = (termId) => {
        const term = semesterOptions.find((option) => String(option.id) === termId);
        reload({ term_id: termId, cutoff_start: constrainCutoff(filters.cutoff_start, term).start });
    };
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
    const absentFacultyGroups = [...(classReport?.absent_faculty || []).reduce((groups, row) => {
        const key = String(row.employee_id ?? row.faculty);
        if (!groups.has(key)) groups.set(key, { employeeId: row.employee_id, faculty: row.faculty, sessions: [] });
        groups.get(key).sessions.push(row);
        return groups;
    }, new Map()).values()];
    const weeklyView = <WeeklyClassAttendance rows={weekly.rows} weekStart={filters.week_start} moveWeek={moveWeek} onWeekChange={(week_start) => reload({ week_start })} admin={admin} employees={employees} selectedEmployeeId={filters.employee_id} onFacultySelect={(employee_id) => reload({ employee_id })} facultySelectionRequired={weeklyFacultyRequired} onCorrect={openCorrection} />;
    const records = (
        <section className={admin ? undefined : 'panel'} aria-label="Class attendance records">
            {!admin && <div className="panel-heading"><h2>Class attendance records</h2></div>}
            <div className="list-filters">
                {!admin && <>
                    <SemesterPicker compact value={filters.term_id} />
                    <CutoffPicker termId={filters.term_id} value={filters.cutoff_start} onChange={changeCutoff} />
                </>}
                <label>Room
                    <select value={filters.room_id || ''} onChange={(event) => reload({ room_id: event.target.value })}>
                        <option value="">All rooms</option>
                        {rooms.map((room) => <option key={room.id} value={room.id}>{room.code}</option>)}
                    </select>
                </label>
                <AttendanceStatusFilter value={filters.status} onChange={(status) => reload({ status })} />
            </div>
            <div className="table-wrap"><table><thead><tr><th>Date</th><th>Faculty</th><th>Subject / Section</th><th>Room</th><th>Schedule</th><th>IN</th><th>OUT</th><th>Status</th>{admin && <th>Action</th>}</tr></thead><tbody>{logs.data.length ? logs.data.map((log) => <tr key={log.id}><td>{formatDate(log.attendance_date)}</td><td>{fullName(log.employee)}</td><td>{log.subject} / {log.section}</td><td>{log.room_code || 'Not assigned'}</td><td>{time12(log.scheduled_start)} – {time12(log.scheduled_end)}</td><td>{time12(log.time_in)}</td><td>{time12(log.time_out)}</td><td><AttendanceStatus record={log} />{log.school_attendance_warning && <small className="school-warning">No School IN</small>}</td>{admin && <td className="attendance-actions">{log.has_record && log.time_in && !log.time_out && <button onClick={() => openCorrection(log)}>Correct OUT</button>}{log.room_conflicts?.length > 0 && <button className="ui-warning" onClick={() => openResolution(log)}>Resolve conflict</button>}</td>}</tr>) : <tr><td colSpan={admin ? 9 : 8}>No class attendance in this cutoff.</td></tr>}</tbody></table></div>
            <AttendancePagination records={logs} perPage={filters.per_page} onPerPage={(per_page) => reload({ per_page })} label="Class attendance pages" />
        </section>
    );

    return <AppLayout title="Class Attendance" subtitle="Room-based classroom monitoring. Class taps remain separate from the DTR.">
        {admin && classReport ? <>
            <RoomAttendanceReport rows={classReport.rows} weekRows={roomWeekRows} rooms={rooms} filters={filters} moveWeek={moveWeek} onRoomChange={(room_schedule_room) => reload({ room_schedule_room })} onWeekChange={(room_week_start) => reload({ room_week_start })} onCutoffChange={changeCutoff} onTermChange={changeTerm} />
            <details className="panel attendance-disclosure" open={recordsOpen} onToggle={(event) => setRecordsOpen(event.currentTarget.open)}>
                <summary>Attendance Records</summary>
                <div className="attendance-disclosure-content">
                    <div className="attendance-records-links"><Link href="/class-reports">Reports &amp; analytics</Link></div>
                    {records}
                </div>
            </details>
            <details className="panel attendance-disclosure">
                <summary>Weekly View</summary>
                <div className="attendance-disclosure-content">{weeklyView}</div>
            </details>
            <details className="panel attendance-disclosure">
                <summary>Faculty Not Attending Class <span>{absentFacultyGroups.length} faculty</span></summary>
                <div className="attendance-disclosure-content">
                    <div className="table-wrap"><table><thead><tr><th>Faculty</th><th>Missed classes</th><th>Session details</th></tr></thead><tbody>{absentFacultyGroups.length ? absentFacultyGroups.map((group) => <tr key={`absent-${group.employeeId ?? group.faculty}`}><td>{group.faculty}</td><td>{group.sessions.length}</td><td><details className="absent-session-details"><summary>View sessions</summary><ul>{group.sessions.map((row) => <li key={row.key}>{formatDate(row.date)} · {row.subject || '—'} / {row.section || '—'} · {row.room || 'Not assigned'} · {time12(row.scheduled_start)}–{time12(row.scheduled_end)}</li>)}</ul></details></td></tr>) : <tr><td colSpan={3}>No absent faculty in this cutoff.</td></tr>}</tbody></table></div>
                </div>
            </details>
        </> : <>{weeklyView}{records}</>}
        {correcting && <section className="panel correction-panel"><div className="panel-heading"><h2>Correct missing class OUT</h2><button className="ui-secondary" onClick={closeCorrection}>Cancel</button></div><p>{correcting.employee_name || fullName(correcting.employee)} · {correcting.subject} · {correcting.room_code}</p><div className="compact-form-row"><label>Actual OUT<input type="time" value={correction.data.time_out} onChange={(e) => correction.setData('time_out', e.target.value)} /></label><label>Valid reason<textarea value={correction.data.reason} onChange={(e) => correction.setData('reason', e.target.value)} maxLength="1000" /></label><button disabled={correction.processing || !correction.data.time_out || correction.data.reason.length < 5} onClick={saveCorrection}>Save correction</button></div>{Object.values(correction.errors).map((error) => <p className="field-error" key={error}>{error}</p>)}</section>}
        {resolving && <section className="panel conflict-resolution-panel"><div className="panel-heading"><h2>Resolve room conflict</h2><button className="ui-secondary" onClick={closeResolution}>Cancel</button></div><p>Select the valid attendance record to keep. The selected row above will be marked voided and preserved only in the audit trail.</p><div className="compact-form-row conflict-resolution-row"><label>Valid record<select value={conflict.data.valid_attendance_log_id} onChange={(e) => conflict.setData('valid_attendance_log_id', e.target.value)}><option value="">Select valid attendance</option>{resolving.room_conflicts.map((item) => <option value={item.id} key={item.id}>{item.faculty} · {item.subject} / {item.section} · IN {time12(item.time_in)}{item.time_out ? ` · OUT ${time12(item.time_out)}` : ''}</option>)}</select></label><label>Resolution reason<textarea value={conflict.data.reason} onChange={(e) => conflict.setData('reason', e.target.value)} maxLength="1000" placeholder="Explain why this duplicate attendance is invalid" /></label><button className="ui-danger" disabled={conflict.processing || !conflict.data.valid_attendance_log_id || conflict.data.reason.length < 5} onClick={saveResolution}>Void duplicate</button></div>{Object.values(conflict.errors).map((error) => <p className="field-error" key={error}>{error}</p>)}</section>}
    </AppLayout>;
}
