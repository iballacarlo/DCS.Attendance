import { minutesOf, plottingDays } from './weeklyPlotting.js';

const hour = 60;

export function roomTimetable(rows, weekStart) {
    const firstDay = Date.parse(`${weekStart}T00:00:00Z`);
    const days = plottingDays.map((name, index) => ({
        name,
        date: new Date(firstDay + index * 86400000).toISOString().slice(0, 10),
        blocks: [],
        lanes: 1,
    }));
    const byDate = new Map(days.map((day) => [day.date, day]));
    let start = 7 * hour;
    let end = 20 * hour;

    for (const row of rows) {
        const day = byDate.get(row.date);
        const from = minutesOf(row.scheduled_start);
        const to = minutesOf(row.scheduled_end);
        if (!day || !Number.isFinite(from) || !Number.isFinite(to) || from < 0 || to > 24 * hour || from >= to) continue;
        day.blocks.push({ row, from, to });
        start = Math.min(start, Math.floor(from / hour) * hour);
        end = Math.max(end, Math.ceil(to / hour) * hour);
    }

    for (const day of days) {
        day.blocks.sort((first, second) => first.from - second.from || second.to - first.to);
        let laneEnds = [];
        let groupEnd = 0;
        let groupStart = 0;
        const finishGroup = (index) => {
            for (const block of day.blocks.slice(groupStart, index)) block.lanes = laneEnds.length;
            day.lanes = Math.max(day.lanes, laneEnds.length);
        };
        day.blocks.forEach((block, index) => {
            if (block.from >= groupEnd) {
                finishGroup(index);
                groupStart = index;
                groupEnd = 0;
                laneEnds = [];
            }
            const freeLane = laneEnds.findIndex((laneEnd) => laneEnd <= block.from);
            block.lane = freeLane === -1 ? laneEnds.length : freeLane;
            laneEnds[block.lane] = block.to;
            groupEnd = Math.max(groupEnd, block.to);
        });
        finishGroup(day.blocks.length);
    }

    const hours = Array.from({ length: (end - start) / hour }, (_, index) => start + index * hour);
    return { days, hours, start, end };
}
