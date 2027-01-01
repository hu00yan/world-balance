// DeterministicRun controller: watch a DeterministicRun, create the Job that compiles the
// Chaos Mesh experiment into a detsim-seed and runs it twice, then write the verdict back.
package controller

import (
	"context"
	"fmt"
	"regexp"
	"strings"

	batchv1 "k8s.io/api/batch/v1"
	corev1 "k8s.io/api/core/v1"
	apierrors "k8s.io/apimachinery/pkg/api/errors"
	metav1 "k8s.io/apimachinery/pkg/apis/meta/v1"
	"k8s.io/apimachinery/pkg/runtime"
	"k8s.io/apimachinery/pkg/types"
	"k8s.io/utils/ptr"
	ctrl "sigs.k8s.io/controller-runtime"
	"sigs.k8s.io/controller-runtime/pkg/client"
	"sigs.k8s.io/controller-runtime/pkg/log"

	wbv1a1 "github.com/hu00yan/world-balance/deploy/operator/api/v1alpha1"
)

const (
	phasePending   = "Pending"
	phaseRunning   = "Running"
	phaseSucceeded = "Succeeded"
	phaseFailed    = "Failed"
	phaseRefused   = "Refused"

	labelRun     = "wb.dev/deterministicrun"
	verdictLabel = "wb.dev/verdict"
)

// DeterministicRunReconciler reconciles a DeterministicRun object.
type DeterministicRunReconciler struct {
	client.Client
	Scheme *runtime.Scheme
}

var verdictRe = regexp.MustCompile(`^RESULT: (\S+) plan=(\S+) trace-hash=(\S+)`)

// Reconcile renders the ConfigMap (the Chaos Mesh experiment) and the Job (the runner), then
// reports the Job's verdict in .status.
func (r *DeterministicRunReconciler) Reconcile(ctx context.Context, req ctrl.Request) (ctrl.Result, error) {
	logger := log.FromContext(ctx)

	var run wbv1a1.DeterministicRun
	if err := r.Get(ctx, req.NamespacedName, &run); err != nil {
		return ctrl.Result{}, client.IgnoreNotFound(err)
	}
	if run.Spec.Chaos == "" || run.Spec.Workload.Image == "" {
		return ctrl.Result{}, r.setStatus(ctx, &run, wbv1a1.DeterministicRunStatus{
			Phase:   phaseFailed,
			Message: "spec.chaos and spec.workload.image are required",
		})
	}

	jobName := run.Name + "-wb"
	cmName := jobName + "-chaos"

	// 1. the Chaos Mesh experiment, as a ConfigMap the pod reads at /chaos/chaos.yaml
	var cm corev1.ConfigMap
	err := r.Get(ctx, types.NamespacedName{Namespace: run.Namespace, Name: cmName}, &cm)
	if apierrors.IsNotFound(err) {
		cm = corev1.ConfigMap{
			ObjectMeta: metav1.ObjectMeta{Name: cmName, Namespace: run.Namespace, Labels: labelsFor(&run)},
			Data:       map[string]string{"chaos.yaml": run.Spec.Chaos},
		}
		if err := ctrl.SetControllerReference(&run, &cm, r.Scheme); err != nil {
			return ctrl.Result{}, err
		}
		if err := r.Create(ctx, &cm); err != nil {
			return ctrl.Result{}, err
		}
		return ctrl.Result{Requeue: true}, nil
	} else if err != nil {
		return ctrl.Result{}, err
	}

	// 2. the Job: compile -> wb run --repeat N -> verdict in the termination message
	var job batchv1.Job
	err = r.Get(ctx, types.NamespacedName{Namespace: run.Namespace, Name: jobName}, &job)
	if apierrors.IsNotFound(err) {
		job = r.buildJob(&run, jobName, cmName)
		if err := ctrl.SetControllerReference(&run, &job, r.Scheme); err != nil {
			return ctrl.Result{}, err
		}
		if err := r.Create(ctx, &job); err != nil {
			return ctrl.Result{}, err
		}
		logger.Info("created job", "job", jobName)
		return ctrl.Result{}, r.setStatus(ctx, &run, wbv1a1.DeterministicRunStatus{
			Phase: phaseRunning, JobName: jobName, Message: "job created",
		})
	} else if err != nil {
		return ctrl.Result{}, err
	}

	// 3. observe: a finished Job carries the verdict in the pod's termination message
	if job.Status.Succeeded > 0 || job.Status.Failed > 0 {
		verdict, msg := r.podVerdict(ctx, &job)
		st := wbv1a1.DeterministicRunStatus{JobName: jobName, Message: msg}
		if m := verdictRe.FindStringSubmatch(verdict); m != nil {
			st.PlanHash, st.TraceHash, st.Message = m[2], m[3], verdict
			ok := m[1] == "MATCH"
			st.Match = &ok
			switch m[1] {
			case "MATCH":
				if job.Status.Succeeded > 0 {
					st.Phase = phaseSucceeded
				} else {
					st.Phase = phaseFailed
				}
			case "REFUSED":
				st.Phase = phaseRefused
			default:
				st.Phase = phaseFailed
			}
		} else if job.Status.Succeeded > 0 {
			st.Phase = phaseSucceeded
			st.Message = verdict
		} else {
			st.Phase = phaseFailed
			st.Message = verdict
			if st.Message == "" {
				st.Message = "job failed without a verdict"
			}
		}
		if err := r.setStatus(ctx, &run, st); err != nil {
			return ctrl.Result{}, err
		}
		if st.Phase == phaseSucceeded || st.Phase == phaseFailed || st.Phase == phaseRefused {
			return ctrl.Result{}, nil
		}
		return ctrl.Result{}, nil
	}

	return ctrl.Result{}, r.setStatus(ctx, &run, wbv1a1.DeterministicRunStatus{
		Phase: phaseRunning, JobName: jobName, Message: "waiting for the job",
	})
}

func labelsFor(run *wbv1a1.DeterministicRun) map[string]string {
	return map[string]string{labelRun: run.Name}
}

func (r *DeterministicRunReconciler) buildJob(run *wbv1a1.DeterministicRun, jobName, cmName string) batchv1.Job {
	repeat := fmt.Sprintf("%d", wbv1a1.UseRepeat(run))
	sc := &corev1.SecurityContext{}
	if wbv1a1.UseSysPtrace(run) {
		sc.Capabilities = &corev1.Capabilities{Add: []corev1.Capability{"SYS_PTRACE"}}
	}
	labels := labelsFor(run)
	job := batchv1.Job{
		ObjectMeta: metav1.ObjectMeta{Name: jobName, Namespace: run.Namespace, Labels: labels},
		Spec: batchv1.JobSpec{
			BackoffLimit: ptr.To[int32](0),
			Template: corev1.PodTemplateSpec{
				ObjectMeta: metav1.ObjectMeta{Labels: labels},
				Spec: corev1.PodSpec{
					RestartPolicy: corev1.RestartPolicyNever,
					NodeSelector:  run.Spec.NodeSelector,
					Containers: []corev1.Container{{
						Name:            "wb",
						Image:           run.Spec.Workload.Image,
						ImagePullPolicy: corev1.PullPolicy(run.Spec.ImagePullPolicy),
						Args:            run.Spec.Workload.Command,
						Env: []corev1.EnvVar{
							{Name: "CHAOS_FILE", Value: "/chaos/chaos.yaml"},
							{Name: "WB_REPEAT", Value: repeat},
							{Name: "WB_EXPECT_EXIT", Value: fmt.Sprintf("%d", run.Spec.ExpectExit)},
						},
						SecurityContext: sc,
						VolumeMounts: []corev1.VolumeMount{
							{Name: "chaos", MountPath: "/chaos", ReadOnly: true},
							{Name: "work", MountPath: "/work"},
						},
					}},
					Volumes: []corev1.Volume{
						{Name: "chaos", VolumeSource: corev1.VolumeSource{
							ConfigMap: &corev1.ConfigMapVolumeSource{
								LocalObjectReference: corev1.LocalObjectReference{Name: cmName},
							},
						}},
						{Name: "work", VolumeSource: corev1.VolumeSource{EmptyDir: &corev1.EmptyDirVolumeSource{}}},
					},
				},
			},
		},
	}
	if run.Spec.TTLSecondsAfterFinished > 0 {
		job.Spec.TTLSecondsAfterFinished = ptr.To(run.Spec.TTLSecondsAfterFinished)
	}
	return job
}

// podVerdict reads the termination message the runner writes to /dev/termination-log.
func (r *DeterministicRunReconciler) podVerdict(ctx context.Context, job *batchv1.Job) (verdict, message string) {
	var pods corev1.PodList
	if err := r.List(ctx, &pods, client.InNamespace(job.Namespace),
		client.MatchingLabels{labelRun: job.Labels[labelRun]}); err != nil {
		return "", "cannot list pods: " + err.Error()
	}
	for i := range pods.Items {
		p := &pods.Items[i]
		for _, cs := range p.Status.ContainerStatuses {
			if cs.State.Terminated != nil && cs.State.Terminated.Message != "" {
				return strings.TrimSpace(cs.State.Terminated.Message), cs.State.Terminated.Message
			}
			if cs.State.Waiting != nil && cs.State.Waiting.Reason != "" {
				message = "pod waiting: " + cs.State.Waiting.Reason + " " + cs.State.Waiting.Message
			}
		}
	}
	return "", message
}

func (r *DeterministicRunReconciler) setStatus(ctx context.Context, run *wbv1a1.DeterministicRun,
	st wbv1a1.DeterministicRunStatus) error {
	st.ObservedGeneration = run.Generation
	run.Status = st
	return r.Status().Update(ctx, run)
}

// SetupWithManager registers the controller: one DeterministicRun owns its ConfigMap and Job.
func (r *DeterministicRunReconciler) SetupWithManager(mgr ctrl.Manager) error {
	return ctrl.NewControllerManagedBy(mgr).
		For(&wbv1a1.DeterministicRun{}).
		Owns(&batchv1.Job{}).
		Owns(&corev1.ConfigMap{}).
		Complete(r)
}
