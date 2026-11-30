import { sessionIndicators, sessionStatusLabels } from './classAnalytics.js';
import { formatDate } from './format.js';

const facultyId = (row) => String(row.employee_id ?? '');

function statusKeys(row) {
    const keys = sessionIndicators(row).map(({ key }) => key);
    if (keys.includes('late') && keys.includes('undertime')) keys.push('late_undertime');
    return keys;
}

export function roomAttendanceOptions(rows) {
    const options = { date: new Set(), faculty: new Map(), subject: new Set(), section: new Set(), status: new Set() };
    for (const row of rows) {
        options.date.add(row.date);
        if (facultyId(row)) options.faculty.set(facultyId(row), row.faculty);
        if (row.subject) options.subject.add(row.subject);
        if (row.section) options.section.add(row.section);
        statusKeys(row).forEach((key) => options.status.add(key));
    }

    const textOptions = (values) => [...values].sort((a, b) => a.localeCompare(b, 'en-PH', { numeric: true }))
        .map((value) => [value, value]);
    const faculty = [...options.faculty].sort(([, a], [, b]) => a.localeCompare(b, 'en-PH'));
    const nameCounts = new Map();
    faculty.forEach(([, name]) => nameCounts.set(name, (nameCounts.get(name) || 0) + 1));

    return {
        date: [...options.date].sort().map((date) => [date, formatDate(date)]),
        faculty: faculty.map(([id, name]) => [id, nameCounts.get(name) > 1 ? `${name} (ID ${id})` : name]),
        subject: textOptions(options.subject),
        section: textOptions(options.section),
        status: Object.entries(sessionStatusLabels).filter(([key]) => options.status.has(key)),
    };
}

export function filterRoomAttendance(rows, { date, faculty, subject, section, status }) {
    return rows.filter((row) =>
        (!date || row.date === date)
        && (!faculty || facultyId(row) === faculty)
        && (!subject || row.subject === subject)
        && (!section || row.section === section)
        && (!status || statusKeys(row).includes(status)));
}
