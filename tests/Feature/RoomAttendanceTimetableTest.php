<?php

namespace Tests\Feature;

use App\Models\AttendanceLog;
use App\Models\Employee;
use App\Models\Room;
use App\Models\User;
use Illuminate\Foundation\Testing\RefreshDatabase;
use Illuminate\Support\Carbon;
use Inertia\Testing\AssertableInertia as Assert;
use Tests\TestCase;

class RoomAttendanceTimetableTest extends TestCase
{
    use RefreshDatabase;

    public function test_room_and_faculty_weekly_views_are_scoped_to_their_roles(): void
    {
        $this->travelTo(Carbon::parse('2026-10-22 12:00', 'Asia/Manila'));
        $room = Room::create(['code' => 'A-304', 'is_active' => true]);
        $otherRoom = Room::create(['code' => 'A-305', 'is_active' => true]);
        $faculty = Employee::create(['employee_no' => 'ROOM-WEEK', 'first_name' => 'Test', 'last_name' => 'Faculty', 'status' => 'active', 'rate_amount' => 0]);
        $faculty->schedules()->create([
            'day_of_week' => 6, 'schedule_type' => 'class', 'subject' => 'SATURDAY CLASS', 'section' => 'BSCS 1A', 'class_mode' => 'laboratory',
            'start_time' => '13:30', 'end_time' => '16:30', 'room_id' => $room->id,
        ]);
        foreach ([['2026-10-12', $room, 'MONDAY CLASS'], ['2026-10-16', $otherRoom, 'OTHER ROOM'], ['2026-10-17', null, 'NO ROOM']] as [$date, $assignedRoom, $subject]) {
            AttendanceLog::create([
                'employee_id' => $faculty->id, 'attendance_date' => $date, 'schedule_type' => 'class', 'class_mode' => 'lecture',
                'subject' => $subject, 'section' => 'BSCS 1A', 'room_id' => $assignedRoom?->id, 'room_code' => $assignedRoom?->code,
                'scheduled_start' => '08:00', 'scheduled_end' => '10:00', 'time_in' => '08:10', 'time_out' => '09:55', 'is_legacy' => false,
            ]);
        }

        $this->actingAs(User::factory()->create(['role' => 'admin']));
        $this->get('/attendance')->assertInertia(fn (Assert $page) => $page
            ->where('filters.room_week_start', '2026-10-19')->has('roomWeekRows', 0)->missing('weekly'));

        $url = '/attendance?cutoff_start=2026-10-16&week_start=2026-10-19&room_week_start=2026-10-15&room_schedule_room=';
        $this->get($url.$room->id)->assertInertia(fn (Assert $page) => $page
            ->where('filters.cutoff_start', '2026-10-16')->missing('filters.week_start')->where('filters.room_week_start', '2026-10-12')
            ->missing('weekly')
            ->has('roomWeekRows', 2)->where('roomWeekRows.0.subject', 'MONDAY CLASS')->where('roomWeekRows.0.late_minutes', 0)
            ->where('roomWeekRows.0.early_departure_minutes', 0)->where('roomWeekRows.0.time_in', '08:10')->where('roomWeekRows.0.time_out', '09:55')
            ->where('roomWeekRows.1.subject', 'SATURDAY CLASS')->where('roomWeekRows.1.status', 'missed'));
        $this->get($url.$otherRoom->id)->assertInertia(fn (Assert $page) => $page
            ->has('roomWeekRows', 1)->where('roomWeekRows.0.subject', 'OTHER ROOM'));
        $this->get($url.'unassigned')->assertInertia(fn (Assert $page) => $page
            ->has('roomWeekRows', 1)->where('roomWeekRows.0.subject', 'NO ROOM'));
        $this->get($url.'invalid')->assertSessionHasErrors('room_schedule_room');

        $this->actingAs(User::factory()->create(['role' => 'faculty', 'employee_id' => $faculty->id]));
        $this->get($url.$room->id)->assertInertia(fn (Assert $page) => $page
            ->has('weekly.rows', 1)->where('weekly.rows.0.subject', 'SATURDAY CLASS')
            ->missing('roomWeekRows')->missing('classReport')->missing('filters.room_schedule_room'));

        $this->actingAs(User::factory()->create(['role' => 'faculty', 'employee_id' => null]));
        $this->get($url.$room->id)->assertInertia(fn (Assert $page) => $page->has('weekly.rows', 0)->missing('roomWeekRows'));
    }
}
