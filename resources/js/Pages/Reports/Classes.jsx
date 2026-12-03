import { router, usePage } from '@inertiajs/react';
import { useEffect, useRef, useState } from 'react';
import AppLayout from '../../Layouts/AppLayout';
import FacultyCombobox from '../../components/FacultyCombobox';
import SemesterPicker from '../../components/SemesterPicker';
import ReportAnalytics from '../../components/ReportAnalytics';
import ReportPopover from '../../components/ReportPopover';
import useDebouncedFilters from '../../hooks/useDebouncedFilters';
import useRealtimeReload from '../../hooks/useRealtimeReload';
import { classReportView } from '../../lib/classAnalytics';
import { fullName, formatDate } from '../../lib/format';
import { openPdfPrintWindow, sendPdfToPrint } from '../../lib/documents';
import { currentCutoff, constrainCutoff } from '../../lib/cutoff';
import '../../../css/classReports.css';

const normalize = (f) => Object.fromEntries(['term_id', 'cutoff_start', 'month', 'year', 'employee_id', 'subject', 'section', 'class_mode', 'room_id'].map((key) => [key, String(f[key] || '')]));
export default function Classes({ report, employees, subjects, sections, rooms = [], months = [] }) {
    const { semesterOptions = [] } = usePage().props;
    const now = new Date();
    const initialFilters = useRef(normalize({ month: now.getMonth() + 1, year: now.getFullYear(), cutoff_start: currentCutoff().start }));
    const applied = JSON.stringify(normalize(report.filters));
    const [filters, setFilters] = useState(() => normalize(report.filters));
    const [busy, setBusy] = useState(false);
    const [error, setError] = useState('');
    const hasFilterChanges = JSON.stringify(normalize(filters)) !== JSON.stringify(initialFilters.current);
    const pending = JSON.stringify(filters) !== applied;
    useDebouncedFilters('/class-reports', filters, { enabled: !busy, delay: 450 });
    const refreshing = useRealtimeReload(['report', 'subjects', 'sections'], 15000, !pending && !busy);
    useEffect(() => { setFilters(JSON.parse(applied)); }, [applied]);
    const update = (field, value) => setFilters((old) => ({ ...old, [field]: String(value || ''),
        ...(['employee_id', 'cutoff_start', 'month', 'year'].includes(field) ? { subject: '', section: '' } : field === 'subject' ? { section: '' } : {}),
    }));
    const openReview = () => router.get('/attendance', {
        cutoff_start: report.filters.cutoff_start, term_id: report.filters.term_id || undefined,
        employee_id: report.filters.employee_id || undefined, room_id: report.filters.room_id || undefined,
        status: 'for_review',
    }, { preserveScroll: true });
    const download = async (kind) => {
        const popup = kind === 'print' ? openPdfPrintWindow() : null;
        if (kind === 'print' && !popup) { setError('Allow pop-ups for this site, then select Print again.'); return; }
        setBusy(true); setError('');
        try {
            const { exportClassReport, makeClassReportPdf } = await import('../../lib/classReportExport');
            const exportView = classReportView(report, '');
            if (kind === 'print') sendPdfToPrint(await makeClassReportPdf(exportView), popup);
            else await exportClassReport(exportView, kind);
        } catch { popup?.close(); setError('Could not prepare the report. Please try again.'); }
        finally { setBusy(false); }
    };
    return <AppLayout title="Class Reports & Analytics" >
        <div className="class-report-page">
        <section className="panel print-hidden class-report-toolbar">
            <div className="list-filters class-report-filters">
                <div className="report-period-filters">
                    <SemesterPicker compact value={filters.term_id} onChange={(term_id) => setFilters((old) => ({ ...old, term_id, cutoff_start: constrainCutoff(old.cutoff_start, semesterOptions.find((term) => String(term.id) === String(term_id))).start, subject: '', section: '' }))} />
                    <label className="report-month-filter">Month<select value={filters.month} onChange={(e) => update('month', e.target.value)}>{months.map((month) => <option key={month.value} value={month.value}>{month.label}</option>)}</select></label>
                    <label className="report-year-filter">Year<input type="number" min="2000" max="2100" value={filters.year} onChange={(e) => update('year', e.target.value)} /></label>
                    <button type="button" className="ui-control ui-action ui-secondary report-action-reset" disabled={busy || !hasFilterChanges} onClick={() => setFilters({ ...initialFilters.current })}>Reset filters</button>
                </div>
                <div className="report-class-filters">
                <FacultyCombobox employees={employees} selectedId={filters.employee_id} allowClear onSelect={(id) => update('employee_id', id)} />
                {[['subject', 'Subject', subjects], ['section', 'Section', sections], ['class_mode', 'Class mode', ['lecture', 'laboratory']]].map(([field, label, options]) => <label key={field}>{label}<select value={filters[field]} disabled={field !== 'class_mode' && (String(report.filters.term_id || '') !== filters.term_id || String(report.filters.employee_id || '') !== filters.employee_id || String(report.filters.month || '') !== filters.month || String(report.filters.year || '') !== filters.year || (field === 'section' && String(report.filters.subject || '') !== filters.subject))} onChange={(e) => update(field, e.target.value)}><option value="">All</option>{options.map((o) => <option key={o} value={o}>{o}</option>)}</select></label>)}
                <label>Room<select value={filters.room_id} onChange={(e) => update('room_id', e.target.value)}><option value="">All rooms</option>{rooms.map((room) => <option key={room.id} value={room.id}>{room.code}</option>)}</select></label>
                </div>
            </div>
            <div className="report-update-bar">
                <div className="report-context"><strong>Monthly report · {months.find((m) => String(m.value) === String(report.filters.month))?.label || formatDate(report.filters.start_date)} {report.filters.year}</strong><span>{[['Faculty', employees.find((e) => String(e.id) === String(report.filters.employee_id)) && fullName(employees.find((e) => String(e.id) === String(report.filters.employee_id)))], ['Room', rooms.find((r) => String(r.id) === String(report.filters.room_id))?.code], ['Subject', report.filters.subject], ['Section', report.filters.section], ['Mode', report.filters.class_mode]].filter(([, v]) => v).map(([k, v]) => `${k}: ${v}`).join(' | ') || 'All rooms, faculty, subjects, sections, and modes'}</span>{pending && <small role="status">Updating filters...</small>}</div>
                <div className="report-export-control"><ReportPopover label={busy ? 'Preparing report...' : 'Export report'} className="report-export-menu">
                    {[['print', 'Print'], ['pdf', 'Download PDF'], ['excel', 'Download Excel']].map(([kind, label]) => <button type="button" key={kind} data-close-popover className="ui-control ui-action ui-secondary" disabled={busy || pending} onClick={() => download(kind)}>{label}</button>)}
                </ReportPopover></div>
            </div>
            {error && <p role="alert" className="field-error">{error}</p>}
        </section>
        <div aria-busy={pending || refreshing}><ReportAnalytics key={applied} report={report} onReview={openReview} /></div>
        </div>
    </AppLayout>;
}
