import { sessionIndicators } from './classAnalytics.js';
import { formatDate, time12 } from './format.js';

export const monthlyRoomTitle = 'Monthly Room Attendance Report';
export const monthlyRoomLogo = '/images/cvsu-routing-report-logo.jpg';
export const monthlyRoomLetterhead = [
    'Republic of the Philippines',
    'CAVITE STATE UNIVERSITY',
    'Imus City Campus',
    'Cavite Civic Center Palico IV, Imus City, Cavite',
    '(046) 471-66-07 / (046) 471-67-70 / (046) 686-2349',
    'www.cvsu.edu.ph',
    'Department of Computer Studies',
];

export const monthlyRoomColumns = ['Date', 'Faculty Name', 'Subject', 'Section', 'Schedule', 'IN', 'OUT', 'Remarks'];
export const monthlyRoomPeriod = ({ start_date, end_date }) => `${formatDate(start_date)} – ${formatDate(end_date)}`;
export const noMonthlyRoomSessions = 'No class sessions for this room and month.';

export function monthlyRoomCells(row) {
    return [
        formatDate(row.date), row.faculty, row.subject || '—', row.section || '—',
        `${time12(row.scheduled_start)} – ${time12(row.scheduled_end)}`,
        time12(row.time_in), time12(row.time_out),
        [...sessionIndicators(row).map(({ label }) => label), row.school_attendance_warning && 'No School IN', row.exclusion]
            .filter(Boolean).join('\n'),
    ];
}
