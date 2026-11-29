import test from 'node:test';
import assert from 'node:assert/strict';
import { readFile } from 'node:fs/promises';
import { transform } from 'esbuild';
import React from 'react';
import { renderToStaticMarkup } from 'react-dom/server';

const sourceUrl = new URL('../../resources/js/components/WeeklyClassAttendance.jsx', import.meta.url);
const source = await readFile(sourceUrl, 'utf8');
const { code } = await transform(source, { loader: 'jsx', format: 'esm', jsx: 'automatic' });
const resolved = code.replace(/from "([^"]+)"/g, (_, specifier) => {
    const url = specifier.startsWith('.') ? new URL(`${specifier}.js`, sourceUrl).href : import.meta.resolve(specifier);
    return `from ${JSON.stringify(url)}`;
});
const { default: WeeklyClassAttendance, weeklyStatusKey } = await import(`data:text/javascript;base64,${Buffer.from(resolved).toString('base64')}`);
const row = (overrides = {}) => ({ key: 'row-1', date: '2026-11-10', faculty: 'Faculty One', subject: 'ITEC 116', section: 'BSIT 4A', room: 'CL 1',
    scheduled_start: '08:00:00', scheduled_end: '10:00:00', time_in: null, time_out: null, late_minutes: null, early_departure_minutes: null, status: 'upcoming', ...overrides });
const render = (rows) => renderToStaticMarkup(React.createElement(WeeklyClassAttendance, {
    rows, weekStart: '2026-11-09', moveWeek: (value) => value, onWeekChange: () => {},
}));

test('weekly attendance shows continuous full-color status blocks with no time columns', () => {
    const html = render([row(), row({ key: 'row-2', date: '2026-11-12', subject: 'DCIT 24' })]);
    assert.match(html, /<table class="weekly-plot-attendance">/);
    assert.match(html, /<th class="weekly-day-header-cell">/);
    assert.match(html, />Tuesday</);
    assert.match(html, />Thursday</);
    assert.equal(html.includes('>Monday<'), false);
    assert.equal((html.match(/weekly-plot-session status-upcoming/g) || []).length, 2);
    assert.match(html, /<strong>BSIT 4A<\/strong><span>CL 1<\/span>/);
    assert.match(html, /08:00 AM – 10:00 AM/);
    assert.match(html, /aria-label="Previous week"/);
    assert.match(html, /aria-label="Current week"/);
    assert.match(html, /aria-label="Next week"/);
    assert.equal(html.includes('>Previous<'), false);
    assert.equal(html.includes('>Current week<'), false);
    assert.equal(html.includes('>Time<'), false);
    assert.equal(html.includes('>From<'), false);
    assert.match(html, /IN <strong>—<\/strong>/);
    assert.match(html, /Undertime: 0 min/);
    assert.equal(html.includes('weekly-attendance-grid'), false);
    assert.equal(html.includes('No scheduled classes or activities'), false);
});

test('weekly attendance has an empty state and accessible expandable rows', () => {
    assert.match(render([]), /No scheduled classes this week/);
    const html = render([row()]);
    assert.match(html, /weekly-plot-attendance-scroll/);
    assert.match(html, /<button type="button"/);
    assert.match(html, /aria-expanded="false"/);
    assert.match(source, /row\.schedule_type === 'class'/);
    assert.match(source, /weekly-plot-day-blocks/);
    assert.match(source, /status-\$\{visualStatus\}/);
    assert.doesNotMatch(source, /Correct missing OUT|FacultyCombobox/);
});

test('weekly attendance excludes consultation and lunch rows defensively', () => {
    const html = render([
        row(),
        row({ key: 'consultation', subject: 'Consultation', schedule_type: 'consultation' }),
        row({ key: 'lunch', subject: 'Lunch break', schedule_type: 'lunch_break' }),
    ]);
    assert.match(html, /ITEC 116/);
    assert.equal(html.includes('Consultation'), false);
    assert.equal(html.includes('Lunch break'), false);
});

test('weekly attendance status mapping keeps all monitoring states distinct', () => {
    assert.equal(weeklyStatusKey(row({ status: 'complete', late_minutes: 0, early_departure_minutes: 0 })), 'on-time');
    assert.equal(weeklyStatusKey(row({ status: 'complete', late_minutes: 5, early_departure_minutes: 0 })), 'late');
    assert.equal(weeklyStatusKey(row({ status: 'complete', late_minutes: 0, early_departure_minutes: 5 })), 'undertime');
    assert.equal(weeklyStatusKey(row({ status: 'complete', late_minutes: 5, early_departure_minutes: 5 })), 'late-undertime');
    assert.equal(weeklyStatusKey(row({ status: 'missed' })), 'absent');
    assert.equal(weeklyStatusKey(row({ status: 'incomplete' })), 'review');
    assert.equal(weeklyStatusKey(row({ status: 'upcoming' })), 'upcoming');
});
