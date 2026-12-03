<?php

namespace Tests\Feature;

use App\Models\AcademicTerm;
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

    public function test_room_attendance_defaults_to_the_current_semester_and_respects_explicit_choices(): void
    {
        $this->travelTo(Carbon::parse('2026-11-30 12:00', 'Asia/Manila'));
        $current = AcademicTerm::create(['school_year' => '2026-2027', 'semester' => 'First Semester', 'start_date' => '2026-08-01', 'end_date' => '2026-12-31', 'status' => 'active']);
        $previous = AcademicTerm::create(['school_year' => '2025-2026', 'semester' => 'Second Semester', 'start_date' => '2026-01-01', 'end_date' => '2026-05-31', 'status' => 'ended']);
        $room = Room::create(['code' => 'A-304', 'is_active' => true]);
        $this->actingAs(User::factory()->create(['role' => 'admin']));

        $this->get('/attendance')->assertInertia(fn (Assert $page) => $page
            ->where('filters.term_id', (string) $current->id)
            ->where('filters.cutoff_start', '2026-11-16'));
        $this->get('/attendance?term_id='.$previous->id)->assertInertia(fn (Assert $page) => $page
            ->where('filters.term_id', (string) $previous->id)
            ->where('filters.cutoff_start', '2026-05-16'));
        $this->get('/attendance?term_id=')->assertInertia(fn (Assert $page) => $page
            ->where('filters.term_id', (string) $current->id));
        $this->get('/attendance?term_id=all')->assertInertia(fn (Assert $page) => $page
            ->where('filters.term_id', 'all'));

        $url = '/attendance/room-monthly-report?year=2026&month=11&room_schedule_room='.$room->id;
        $this->getJson($url)->assertOk()->assertJsonPath('filters.semester', $current->label);
        $this->getJson($url.'&term_id=')->assertOk()->assertJsonPath('filters.semester', $current->label);
        $this->getJson($url.'&term_id=all')->assertOk()->assertJsonPath('filters.semester', 'All semesters');
    }

    public function test_monthly_export_data_respects_room_month_semester_and_access(): void
    {
        $this->travelTo(Carbon::parse('2026-11-02 12:00', 'Asia/Manila'));
        $term = AcademicTerm::create(['school_year' => '2026-2027', 'semester' => 'First Semester', 'start_date' => '2026-09-01', 'end_date' => '2026-12-31', 'status' => 'active']);
        $room = Room::create(['code' => 'A-304', 'is_active' => true]);
        $otherRoom = Room::create(['code' => 'A-305', 'is_active' => true]);
        $faculty = Employee::create(['employee_no' => 'ROOM-MONTH', 'first_name' => 'Test', 'last_name' => 'Faculty', 'status' => 'active', 'rate_amount' => 0]);
        foreach ([['2026-09-30', $room], ['2026-10-01', $room], ['2026-10-31', $room],
            ['2026-10-12', $otherRoom], ['2026-10-13', null], ['2026-11-01', $room]] as [$date, $assignedRoom]) {
            AttendanceLog::create([
                'employee_id' => $faculty->id, 'academic_term_id' => $term->id, 'attendance_date' => $date,
                'schedule_type' => 'class', 'class_mode' => 'lecture', 'subject' => 'DCIT 22A', 'section' => 'BSCS 1D',
                'room_id' => $assignedRoom?->id, 'room_code' => $assignedRoom?->code, 'scheduled_start' => '08:00', 'scheduled_end' => '10:00',
                'time_in' => '08:18', 'time_out' => '09:55', 'is_legacy' => false,
            ]);
        }

        $url = '/attendance/room-monthly-report?year=2026&month=10&room_schedule_room=';
        $this->actingAs(User::factory()->create(['role' => 'faculty', 'employee_id' => $faculty->id]))
            ->getJson($url.$room->id)->assertForbidden();
        $this->actingAs(User::factory()->create(['role' => 'admin']));
        $this->getJson($url.$room->id.'&term_id='.$term->id.'&cutoff_start=2026-10-16')->assertOk()
            ->assertJsonPath('filters.room', 'A-304')->assertJsonPath('filters.semester', $term->label)
            ->assertJsonPath('filters.start_date', '2026-10-01')->assertJsonPath('filters.end_date', '2026-10-31')
            ->assertJsonCount(2, 'rows')->assertJsonPath('rows.0.date', '2026-10-01')->assertJsonPath('rows.1.date', '2026-10-31')
            ->assertJsonPath('rows.0.time_in', '08:18')->assertJsonPath('rows.0.time_out', '09:55')
            ->assertJsonPath('summary.late', 2)->assertJsonPath('summary.total_late_minutes', 6)->assertJsonPath('summary.undertime', 0);
        $this->getJson($url.'unassigned')->assertOk()->assertJsonCount(1, 'rows')
            ->assertJsonPath('rows.0.date', '2026-10-13')->assertJsonPath('filters.room', 'Room not assigned');
        $this->getJson($url.$room->id.'&term_id=legacy')->assertOk()->assertJsonCount(0, 'rows')->assertJsonPath('summary.late', 0);
        $this->getJson($url.'invalid')->assertUnprocessable()->assertJsonValidationErrors('room_schedule_room');
    }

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

    public function test_monthly_room_actions_audit_corrections_and_refresh_report_rows(): void
    {
        $this->travelTo(Carbon::parse('2026-10-22 12:00', 'Asia/Manila'));
        $room = Room::create(['code' => 'A-304', 'is_active' => true]);
        $admin = User::factory()->create(['role' => 'admin']);
        $this->actingAs($admin);

        $makeLog = function ($number, $start, $end, $out) use ($room) {
            $faculty = Employee::create(['employee_no' => $number, 'first_name' => 'Test', 'last_name' => $number, 'rate_amount' => 0, 'status' => 'active']);

            return AttendanceLog::create([
                'employee_id' => $faculty->id, 'attendance_date' => '2026-10-12', 'schedule_type' => 'class',
                'class_mode' => 'laboratory', 'subject' => 'DCIT 22A', 'section' => 'BSCS 1A', 'room_id' => $room->id, 'room_code' => $room->code,
                'scheduled_start' => $start, 'scheduled_end' => $end, 'time_in' => $start, 'time_out' => $out, 'is_legacy' => false,
            ]);
        };
        $first = $makeLog('MONTH-FIRST', '07:00', '10:00', '10:30');
        $second = $makeLog('MONTH-NEXT', '10:00', '12:00', '12:00');
        $duplicate = $makeLog('MONTH-DUPLICATE', '10:30', '11:30', null);
        $url = '/attendance/room-monthly-report?year=2026&month=10&room_schedule_room='.$room->id;
        $this->getJson($url)->assertOk()->assertJsonPath('rows.0.log_id', $first->id)
            ->assertJsonPath('rows.0.room_conflicts.0.id', $second->id)
            ->assertJsonPath('rows.0.can_correct_out', true)
            ->assertJsonPath('rows.2.can_correct_out', true);

        $this->from('/attendance')->put('/attendance/'.$first->id.'/correction', ['time_out' => '09:55', 'reason' => 'Verified departure time'])
            ->assertRedirect('/attendance')->assertSessionHasNoErrors();
        $this->assertDatabaseHas('attendance_corrections', [
            'attendance_log_id' => $first->id, 'corrected_by' => $admin->id,
            'previous_time_out' => '10:30', 'corrected_time_out' => '09:55',
        ]);
        $this->from('/attendance')->put('/attendance/'.$first->id.'/correction', ['time_out' => '09:55', 'reason' => 'Verified departure time'])
            ->assertRedirect('/attendance')->assertSessionHasNoErrors();
        $this->assertDatabaseCount('attendance_corrections', 1);
        $this->getJson($url)->assertOk()->assertJsonPath('rows.0.time_out', '09:55')
            ->assertJsonPath('rows.0.can_correct_out', false)
            ->assertJsonPath('rows.1.can_correct_out', true)
            ->assertJsonPath('rows.0.early_departure_minutes', 0)->assertJsonCount(0, 'rows.0.room_conflicts')
            ->assertJsonPath('rows.2.room_conflicts.0.id', $second->id);

        $this->from('/attendance')->put('/attendance/'.$duplicate->id.'/resolve-room-conflict', ['valid_attendance_log_id' => $second->id, 'reason' => 'Verified duplicate attendance'])
            ->assertRedirect('/attendance')->assertSessionHasNoErrors();
        $this->getJson($url)->assertOk()->assertJsonCount(2, 'rows')->assertJsonCount(0, 'rows.1.room_conflicts');
    }
}
