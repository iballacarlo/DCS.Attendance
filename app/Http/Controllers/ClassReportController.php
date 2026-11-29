<?php

namespace App\Http\Controllers;

use App\Models\AcademicTerm;
use App\Models\Employee;
use App\Models\Room;
use App\Services\ClassReportService;
use App\Services\CutoffService;
use App\Services\SemesterScheduleService;
use Illuminate\Http\Request;
use Illuminate\Support\Carbon;
use Illuminate\Validation\ValidationException;
use Inertia\Inertia;

class ClassReportController extends Controller
{
    public function index(Request $request, ClassReportService $service)
    {
        $filters = $request->validate([
            'cutoff_start' => ['nullable', 'date_format:Y-m-d'],
            'start_date' => ['nullable', 'date_format:Y-m-d'], 'end_date' => ['nullable', 'date_format:Y-m-d'],
            'month' => ['nullable', 'integer', 'between:1,12'],
            'year' => ['nullable', 'integer', 'between:2000,2100'],
            'employee_id' => ['nullable', 'integer', 'exists:employees,id'],
            'subject' => ['nullable', 'string', 'max:255'], 'section' => ['nullable', 'string', 'max:255'],
            'class_mode' => ['nullable', 'in:lecture,laboratory'],
            'room_id' => ['nullable', 'integer', 'exists:rooms,id'],
        ]);
        if (! empty($filters['start_date']) && ! empty($filters['end_date']) &&
            (Carbon::parse($filters['end_date'])->lt(Carbon::parse($filters['start_date'])) ||
                Carbon::parse($filters['start_date'])->diffInDays(Carbon::parse($filters['end_date'])) > 366)) {
            throw ValidationException::withMessages(['end_date' => 'Choose an ordered date range of up to 366 days.']);
        }
        $monthly = ! empty($filters['month']) && ! empty($filters['year']);
        if (! $monthly && empty($filters['cutoff_start']) && empty($filters['start_date']) && empty($filters['end_date'])) {
            $today = Carbon::now('Asia/Manila');
            $filters['month'] = $today->month;
            $filters['year'] = $today->year;
            $monthly = true;
        }
        $cutoff = $filters['cutoff_start'] ?? null;
        // Existing dashboard/chart links open the cutoff containing their starting date.
        if (! $cutoff && ! empty($filters['start_date'])) {
            $anchor = Carbon::parse($filters['start_date'], 'Asia/Manila');
            $cutoff = $anchor->copy()->day($anchor->day <= 15 ? 1 : 16)->toDateString();
        }
        $termSelection = SemesterScheduleService::selection($request);
        if ($monthly) {
            $start = Carbon::create((int) $filters['year'], (int) $filters['month'], 1, 0, 0, 0, 'Asia/Manila');
            $end = $start->copy()->endOfMonth();
        } else {
            [$start, $end] = CutoffService::range($cutoff, $termSelection);
        }
        $filters = [
            'term_id' => $termSelection, 'semester_label' => $termSelection === 'legacy' ? 'Legacy / Unassigned' : (AcademicTerm::find((int) $termSelection)?->label ?? 'All semesters'),
            'cutoff_start' => $start->toDateString(),
            'month' => (int) $start->month,
            'year' => (int) $start->year,
            'monthly' => $monthly,
            'start_date' => $start->toDateString(), 'end_date' => $end->toDateString(),
            'employee_id' => $filters['employee_id'] ?? '', 'subject' => $filters['subject'] ?? '',
            'section' => $filters['section'] ?? '', 'class_mode' => $filters['class_mode'] ?? '',
            'room_id' => $filters['room_id'] ?? '',
        ];

        // Choices come from this faculty's actual report sessions, including saved
        // historical class snapshots in this period, never another faculty's classes.
        $basis = $service->build([...$filters, 'subject' => '', 'section' => '', 'class_mode' => '']);
        $sessions = collect($basis['rows']);
        $subjects = $sessions->pluck('subject')->filter(fn ($value) => $value !== null && $value !== '')->unique()->sort()->values();
        if ($filters['subject'] !== '' && ! $subjects->contains($filters['subject'])) {
            $filters['subject'] = '';
            $filters['section'] = '';
        }
        $sections = $sessions->when($filters['subject'] !== '', fn ($rows) => $rows->where('subject', $filters['subject']))
            ->pluck('section')->filter(fn ($value) => $value !== null && $value !== '')->unique()->sort()->values();
        if ($filters['section'] !== '' && ! $sections->contains($filters['section'])) {
            $filters['section'] = '';
        }

        return Inertia::render('Reports/Classes', [
            'report' => $filters['subject'] !== '' || $filters['section'] !== '' || $filters['class_mode'] !== ''
                ? $service->build($filters) : [...$basis, 'filters' => $filters],
            'employees' => Employee::withoutGlobalScopes()->where(function ($query) use ($filters) {
                $query->whereNull('archived_at');
                // Preserve an explicitly opened historical faculty report only.
                if ($filters['term_id'] !== '' && $filters['employee_id'] !== '') {
                    $query->orWhere('id', $filters['employee_id']);
                }
            })->orderBy('last_name')->get(),
            'subjects' => $subjects,
            'sections' => $sections,
            'rooms' => Room::where('is_active', true)->orderBy('code')->get(['id', 'code']),
            'months' => collect(range(1, 12))->map(fn ($month) => ['value' => $month, 'label' => Carbon::create()->month($month)->format('F')]),
        ]);
    }
}
