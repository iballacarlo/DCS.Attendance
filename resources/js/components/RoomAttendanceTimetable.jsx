import { sessionIndicators } from '../lib/classAnalytics';
import { dateToday, formatDate, time12 } from '../lib/format';
import { roomTimetable } from '../lib/roomTimetable';
import { plottingTime } from '../lib/weeklyPlotting';

const classMode = { lecture: 'LEC', laboratory: 'LAB' };
const hourLabel = (minute) => time12(plottingTime(minute % 1440)).replace(/^0/, '').replace(':00', '');
const tapLabel = (value) => value ? time12(value) : '—';

function TimetableGrid({ model, roomLabel }) {
    const { days, hours, start, end } = model;
    const timePosition = (minute) => `${100 * (minute - start) / (end - start)}%`;

    return <div className="room-timetable-scroll" tabIndex={0} aria-label={`${roomLabel} timetable, scroll horizontally for more days`}>
        <div className="room-timetable-grid" style={{
            '--room-hours': hours.length,
            gridTemplateColumns: `6rem ${days.map((day) => `minmax(${10.5 * day.lanes}rem, 1fr)`).join(' ')}`,
        }}>
            <div className="room-timetable-header">Time</div>
            {days.map((day) => <div className="room-timetable-header" key={day.date}>
                <strong>{day.name}</strong><time dateTime={day.date}>{formatDate(day.date)}</time>
            </div>)}
            <div className="room-timetable-times" aria-hidden="true">
                {hours.map((hour) => <span key={hour}>{hourLabel(hour)}–{hourLabel(hour + 60)}</span>)}
            </div>
            {days.map((day) => <div className="room-timetable-day" role="group" aria-label={`${day.name}, ${formatDate(day.date)}`} key={day.date}>
                {day.blocks.map(({ row, from, to, lane, lanes }) => {
                    const statuses = sessionIndicators(row);
                    const tone = statuses.length > 1 ? 'late_undertime' : statuses[0].key;

                    return <div className={`room-timetable-block is-${tone}`} key={row.key}
                        tabIndex={to - from < 60 ? 0 : undefined}
                        title={`${time12(row.scheduled_start)} – ${time12(row.scheduled_end)}`}
                        style={{ top: timePosition(from), bottom: `calc(100% - ${timePosition(to)})`, left: `${100 * lane / lanes}%`, width: `${100 / lanes}%` }}>
                        <div className="room-timetable-statuses">
                            {statuses.map(({ key, label }) => <span key={key} className={`session-status is-${key}`}>{label}</span>)}
                        </div>
                        <span><strong>{row.subject || 'Class'}</strong>{classMode[row.class_mode] && ` · ${classMode[row.class_mode]}`}</span>
                        <span>{[row.section, row.faculty].filter(Boolean).join(' · ')}</span>
                        <span className="room-timetable-taps"><span>IN {tapLabel(row.time_in)}</span><span>OUT {tapLabel(row.time_out)}</span></span>
                    </div>;
                })}
            </div>)}
        </div>
    </div>;
}

export default function RoomAttendanceTimetable({ roomLabel, rows, weekStart, moveWeek, onWeekChange, filtered }) {
    const model = roomTimetable(rows, weekStart);
    const hasClasses = model.days.some((day) => day.blocks.length);

    return <section aria-labelledby="room-timetable-title">
        <div className="room-timetable-toolbar">
            <div><h3 id="room-timetable-title">{roomLabel}</h3><p aria-live="polite">{formatDate(weekStart)} – {formatDate(moveWeek(weekStart, 5))}</p></div>
            <div className="room-timetable-navigation" role="group" aria-label="Change room timetable week">
                <button type="button" className="ui-secondary" onClick={() => onWeekChange(moveWeek(weekStart, -7))}>Previous</button>
                <button type="button" className="ui-secondary" onClick={() => onWeekChange(dateToday())}>Current Week</button>
                <button type="button" className="ui-secondary" onClick={() => onWeekChange(moveWeek(weekStart, 7))}>Next</button>
            </div>
        </div>
        {!hasClasses && <p className="attendance-room-empty" role="status">
            {filtered ? 'No sessions match these filters.' : 'No classes scheduled for this room this week.'}
        </p>}
        {(hasClasses || filtered) && <TimetableGrid model={model} roomLabel={roomLabel} />}
    </section>;
}
