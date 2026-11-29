import assert from 'node:assert/strict';
import { readFile } from 'node:fs/promises';
import test from 'node:test';
import { transform } from 'esbuild';
import React from 'react';
import { renderToStaticMarkup } from 'react-dom/server';
import { roomTimetable } from '../../resources/js/lib/roomTimetable.js';

const weekStart = '2026-10-12';
const session = (key, scheduled_start, scheduled_end, date = weekStart) => ({ key, date, scheduled_start, scheduled_end });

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

test('renders room scheduling details and actual IN and OUT in each class block', async () => {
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
    assert.doesNotMatch(html, /Late|aria-haspopup|<dialog/);
    const incomplete = renderToStaticMarkup(React.createElement(RoomAttendanceTimetable, { ...props, rows: [{ ...row, time_in: null, time_out: null }] }));
    assert.match(incomplete, /IN —.*OUT —/);
    const empty = renderToStaticMarkup(React.createElement(RoomAttendanceTimetable, { ...props, rows: [] }));
    assert.match(empty, /No classes scheduled for this room this week/);
});
