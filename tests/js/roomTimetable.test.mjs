import assert from 'node:assert/strict';
import { readFile } from 'node:fs/promises';
import test from 'node:test';
import { transform } from 'esbuild';
import React from 'react';
import { renderToStaticMarkup } from 'react-dom/server';
import { roomTimetable } from '../../resources/js/lib/roomTimetable.js';
import { filterRoomAttendance, roomAttendanceOptions } from '../../resources/js/lib/roomAttendanceFilters.js';

const weekStart = '2026-10-12';
const session = (key, scheduled_start, scheduled_end, date = weekStart) => ({ key, date, scheduled_start, scheduled_end });

test('room session filters combine five fields and use the statuses visible in both room views', () => {
    const row = { ...session('first', '08:00', '10:00'), employee_id: 1, faculty: 'Dela Cruz, Juan', subject: 'DCIT 22', section: 'BSCS-1A',
        status: 'complete', ended: true, late_minutes: 3, early_departure_minutes: 5 };
    const rows = [row, { ...row, key: 'other faculty', employee_id: 2 }, { ...row, key: 'other date', date: '2026-10-13' },
        { ...row, key: 'other subject', subject: 'DCIT 21' }, { ...row, key: 'other section', section: 'BSCS-1B' },
        { ...row, key: 'on time', late_minutes: 0, early_departure_minutes: 0 },
        { ...row, key: 'in progress', status: 'incomplete', ended: false }];
    const options = roomAttendanceOptions(rows);
    assert.deepEqual(options.faculty, [['1', 'Dela Cruz, Juan (ID 1)'], ['2', 'Dela Cruz, Juan (ID 2)']]);
    assert.deepEqual(options.date, [['2026-10-12', '10/12/2026'], ['2026-10-13', '10/13/2026']]);
    assert.ok(options.status.some(([key]) => key === 'late_undertime'));
    const selection = { date: weekStart, faculty: '1', subject: 'DCIT 22', section: 'BSCS-1A' };
    for (const status of ['late', 'undertime', 'late_undertime']) {
        assert.deepEqual(filterRoomAttendance(rows, { ...selection, status }), [row]);
    }
    assert.deepEqual(filterRoomAttendance(rows, { ...selection, status: 'in_progress' }).map(({ key }) => key), ['in progress']);
    assert.deepEqual(filterRoomAttendance(rows, { ...selection, status: 'missed' }), []);
    assert.deepEqual(filterRoomAttendance(rows, {}), rows);
});

test('expands the hours and preserves precise class times across all six days', () => {
    const rows = [
        session('early', '06:45:00', '08:30:00'),
        session('saturday', '18:30', '20:30', '2026-10-17'),
        session('sunday', '04:00', '06:00', '2026-10-18'),
        session('invalid', null, '10:00'),
    ];
    const { days, hours, start, end } = roomTimetable(rows, weekStart);
    assert.deepEqual(days.map(({ date }) => date), ['12', '13', '14', '15', '16', '17'].map((day) => `2026-10-${day}`));
    assert.equal(start, 6 * 60);
    assert.equal(end, 21 * 60);
    assert.equal(hours.length, 15);
    assert.deepEqual(days[0].blocks.map(({ from, to }) => [from, to]), [[405, 510]]);
    assert.deepEqual(days[5].blocks.map(({ from, to }) => [from, to]), [[1110, 1230]]);
});

test('assigns lanes to overlapping classes and reuses the full column for back-to-back classes', () => {
    const rows = [session('first', '08:00', '10:00'), session('second', '08:30', '09:00'),
        session('third', '09:00', '09:30'), session('next', '10:00', '12:00')];
    const { days: [monday] } = roomTimetable(rows, weekStart);
    assert.equal(monday.lanes, 2);
    assert.deepEqual(monday.blocks.map(({ row, lane, lanes }) => [row.key, lane, lanes]), [
        ['first', 0, 2], ['second', 1, 2], ['third', 1, 2], ['next', 0, 1],
    ]);
});

test('renders actual taps, status labels and matching color classes in the room timetable', async () => {
    const sourceUrl = new URL('../../resources/js/components/RoomAttendanceTimetable.jsx', import.meta.url);
    const { code } = await transform(await readFile(sourceUrl, 'utf8'), { loader: 'jsx', format: 'esm', jsx: 'automatic' });
    const source = code.replace(/from "([^"]+)"/g, (_, name) => {
        const url = name.startsWith('.') ? new URL(`${name}.js`, sourceUrl).href : import.meta.resolve(name);
        return `from ${JSON.stringify(url)}`;
    });
    const { default: RoomAttendanceTimetable } = await import(`data:text/javascript;base64,${Buffer.from(source).toString('base64')}`);
    const row = { ...session('class', '08:00', '09:30'), subject: 'DCIT 22', section: 'BSCS-1A', faculty: 'Ferros', class_mode: 'laboratory',
        status: 'complete', ended: true, time_in: '08:05', time_out: '09:30', late_minutes: 5, early_departure_minutes: 0 };
    const props = { roomLabel: 'A-304', weekStart, moveWeek: () => '2026-10-17' };
    const html = renderToStaticMarkup(React.createElement(RoomAttendanceTimetable, { ...props, rows: [row] }));
    for (const label of ['A-304', 'Monday', 'Saturday', '7 AM–8 AM', '08:00 AM – 09:30 AM', 'DCIT 22', 'LAB', 'BSCS-1A', 'Ferros', 'IN 08:05 AM', 'OUT 09:30 AM']) {
        assert.ok(html.includes(label), label);
    }
    assert.match(html, /room-timetable-block is-late/);
    assert.match(html, /session-status is-late">Late · 5 min/);
    const render = (status) => renderToStaticMarkup(React.createElement(RoomAttendanceTimetable, { ...props, rows: [{ ...row, ...status }] }));
    const combined = render({ early_departure_minutes: 3 });
    assert.match(combined, /room-timetable-block is-late_undertime/);
    assert.match(combined, /session-status is-late">Late · 5 min.*session-status is-undertime">Undertime · 3 min/);
    assert.match(render({ late_minutes: 0 }), /room-timetable-block is-on_time.*session-status is-on_time">On time/);
    assert.match(render({ late_minutes: 0, early_departure_minutes: 3 }), /room-timetable-block is-undertime.*session-status is-undertime">Undertime/);
    assert.match(render({ status: 'incomplete', time_out: null }), /room-timetable-block is-incomplete.*session-status is-incomplete">For review.*OUT —/);
    assert.match(render({ status: 'missed', time_in: null, time_out: null }), /room-timetable-block is-missed.*session-status is-missed">Absent.*IN —.*OUT —/);
    assert.match(render({ status: 'upcoming', ended: false }), /room-timetable-block is-upcoming.*session-status is-upcoming">Not started/);
    assert.match(render({ status: 'in_progress', ended: false }), /room-timetable-block is-in_progress.*session-status is-in_progress">Class in progress/);
    assert.match(render({ status: 'excluded' }), /room-timetable-block is-excluded.*session-status is-excluded">Not required/);
    const empty = renderToStaticMarkup(React.createElement(RoomAttendanceTimetable, { ...props, rows: [] }));
    assert.match(empty, /No classes scheduled for this room this week/);
    const filtered = renderToStaticMarkup(React.createElement(RoomAttendanceTimetable, { ...props, rows: [], filtered: true }));
    assert.match(filtered, /No sessions match these filters/);
    assert.match(filtered, /room-timetable-grid/);
});
