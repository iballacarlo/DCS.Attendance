<?php

namespace App\Http\Controllers;

use App\Models\CalendarEvent;
use App\Models\Employee;
use App\Models\SystemSetting;
use App\Services\RegularHolidayService;
use Illuminate\Http\Request;
use Illuminate\Support\Facades\DB;
use Illuminate\Validation\Rule;
use Inertia\Inertia;

class CalendarController extends Controller
{
    public function index(Request $request)
    {
        $filters = $request->validate(['year' => ['nullable', 'integer', 'between:2000,2100']]);
        $month = $request->input('month', now('Asia/Manila')->format('Y-m'));
        abort_unless(is_string($month) && preg_match('/^\d{4}-(0[1-9]|1[0-2])$/', $month), 422, 'Invalid calendar month.');
        $year = (int) ($filters['year'] ?? substr($month, 0, 4));
        $year = max(2000, min(2100, $year));
        $month = sprintf('%04d-%s', $year, substr($month, 5, 2));
        $canManage = in_array($request->user()->role, ['admin'], true);
        $employee = $request->user()->employee;
        $events = CalendarEvent::with('employees:id,employee_no,first_name,middle_name,last_name,suffix')
            ->whereYear('start_date', '<=', $year)
            ->whereYear('end_date', '>=', $year);
        if (! $canManage) {
            $events->where(function ($query) use ($employee) {
                $query->where('scope_type', 'campus');
                if ($employee) {
                    $query->orWhere(fn ($department) => $department->where('scope_type', 'department')->where('department', $employee->department))
                        ->orWhere(fn ($faculty) => $faculty->where('scope_type', 'faculty')->whereHas('employees', fn ($employees) => $employees->whereKey($employee->id)));
                }
            });
        }

        return Inertia::render('Calendar/Index', [
            'year' => $year,
            'month' => $month,
            'events' => $events->orderBy('start_date')->orderBy('id')->get(),
            'employees' => $canManage ? Employee::where('status', 'active')->orderBy('last_name')->get() : [],
            'departments' => $canManage ? Employee::whereNotNull('department')->distinct()->orderBy('department')->pluck('department') : [],
            'canManage' => $canManage,
            'regularHolidays' => RegularHolidayService::calendarRows($year),
            'holidayPreset' => RegularHolidayService::info($year),
        ]);
    }

    public function store(Request $request)
    {
        $data = $this->validateEvent($request);
        $data['is_paid'] = in_array($data['type'], ['regular_holiday', 'official_school_activity'], true)
            ? true
            : $data['is_paid'];
        $event = DB::transaction(function () use ($request, $data) {
            $event = CalendarEvent::create([
                ...collect($data)->except('employee_ids')->all(),
                'department' => $data['scope_type'] === 'department' ? $data['department'] : null,
                'created_by' => $request->user()->id,
            ]);
            $event->employees()->sync($data['scope_type'] === 'faculty' ? $data['employee_ids'] : []);
            $this->audit($request, 'calendar.created', $event, "Created {$event->title} ({$event->start_date->toDateString()} to {$event->end_date->toDateString()}).");

            return $event;
        });

        return back()->with('success', "{$event->title} added.");
    }

    public function update(Request $request, CalendarEvent $calendarEvent)
    {
        $data = $this->validateEvent($request);
        $data['is_paid'] = in_array($data['type'], ['regular_holiday', 'official_school_activity'], true)
            ? true
            : $data['is_paid'];
        DB::transaction(function () use ($request, $calendarEvent, $data) {
            $calendarEvent->update([
                ...collect($data)->except('employee_ids')->all(),
                'department' => $data['scope_type'] === 'department' ? $data['department'] : null,
            ]);
            $employeeIds = [];
            if ($data['scope_type'] === 'faculty') {
                // Hidden memberships must survive edits made while faculty are archived.
                $archivedIds = DB::table('calendar_event_employee')
                    ->join('employees', 'employees.id', '=', 'calendar_event_employee.employee_id')
                    ->where('calendar_event_id', $calendarEvent->id)
                    ->whereNotNull('employees.archived_at')
                    ->pluck('employees.id')->all();
                $employeeIds = array_values(array_unique([...$data['employee_ids'], ...$archivedIds]));
            }
            $calendarEvent->employees()->sync($employeeIds);
            $this->audit($request, 'calendar.updated', $calendarEvent, "Updated {$calendarEvent->title}.");
        });

        return back()->with('success', 'Entry updated.');
    }

    public function destroy(Request $request, CalendarEvent $calendarEvent)
    {
        $title = $calendarEvent->title;
        $this->audit($request, 'calendar.deleted', $calendarEvent, "Deleted {$title}.");
        $calendarEvent->delete();

        return back()->with('success', "{$title} removed.");
    }

    public function destroyRegularHoliday(Request $request, string $date)
    {
        $holiday = DB::transaction(function () use ($request, $date) {
            $holiday = RegularHolidayService::remove($date);
            abort_unless($holiday, 404);
            if ($holiday->wasRecentlyCreated) {
                $this->audit($request, 'calendar.preset_removed', $holiday, "Removed automatic holiday {$holiday->value} ({$date}).");
            }

            return $holiday;
        });

        return back()->with('success', "{$holiday->value} removed.");
    }

    private function validateEvent(Request $request): array
    {
        return $request->validate([
            'title' => ['required', 'string', 'max:150'],
            'type' => ['required', Rule::in([
                'regular_holiday',
                'special_holiday',
                'official_school_activity',
                'asynchronous',
                'suspension',
            ])],
            'start_date' => ['required', 'date'],
            'end_date' => ['required', 'date', 'after_or_equal:start_date'],
            'is_paid' => ['required', 'boolean'],
            'scope_type' => ['required', Rule::in(['campus', 'department', 'faculty'])],
            'department' => [Rule::requiredIf($request->scope_type === 'department'), 'nullable', 'string', 'max:150'],
            'employee_ids' => [Rule::requiredIf($request->scope_type === 'faculty'), 'array'],
            'employee_ids.*' => ['integer', Rule::exists('employees', 'id')->whereNull('archived_at')],
            'remarks' => ['nullable', 'string', 'max:1000'],
        ]);
    }

    private function audit(Request $request, string $action, CalendarEvent|SystemSetting $record, string $description): void
    {
        DB::table('audit_trails')->insert([
            'action' => $action, 'table_name' => $record->getTable(), 'record_id' => $record->id,
            'description' => $description." By user #{$request->user()->id}.", 'created_at' => now(), 'updated_at' => now(),
        ]);
    }
}
