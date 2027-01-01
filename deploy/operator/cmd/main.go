// wb-operator: reconciles wb.dev/v1alpha1 DeterministicRun objects.
//
// Runs out-of-cluster (KUBECONFIG) or in-cluster; no webhook, no server, no cluster-scoped RBAC.
package main

import (
	"flag"
	"os"

	batchv1 "k8s.io/api/batch/v1"
	corev1 "k8s.io/api/core/v1"
	"k8s.io/apimachinery/pkg/runtime"
	utilruntime "k8s.io/apimachinery/pkg/util/runtime"
	clientgoscheme "k8s.io/client-go/kubernetes/scheme"
	ctrl "sigs.k8s.io/controller-runtime"
	"sigs.k8s.io/controller-runtime/pkg/log/zap"
	metricsserver "sigs.k8s.io/controller-runtime/pkg/metrics/server"

	wbv1a1 "github.com/hu00yan/world-balance/deploy/operator/api/v1alpha1"
	"github.com/hu00yan/world-balance/deploy/operator/internal/controller"
)

func main() {
	var metricsAddr string
	flag.StringVar(&metricsAddr, "metrics-bind-address", "0", "metrics endpoint (0 = disabled)")
	opts := zap.Options{Development: true}
	opts.BindFlags(flag.CommandLine)
	flag.Parse()

	ctrl.SetLogger(zap.New(zap.UseFlagOptions(&opts)))

	scheme := runtime.NewScheme()
	utilruntime.Must(clientgoscheme.AddToScheme(scheme))
	utilruntime.Must(batchv1.AddToScheme(scheme))
	utilruntime.Must(corev1.AddToScheme(scheme))
	utilruntime.Must(wbv1a1.AddToScheme(scheme))

	cfg, err := ctrl.GetConfig()
	if err != nil {
		os.Exit(2)
	}
	mgr, err := ctrl.NewManager(cfg, ctrl.Options{
		Scheme:  scheme,
		Metrics: metricsserver.Options{BindAddress: metricsAddr},
	})
	if err != nil {
		ctrl.Log.Error(err, "new manager")
		os.Exit(1)
	}
	if err := (&controller.DeterministicRunReconciler{
		Client: mgr.GetClient(),
		Scheme: mgr.GetScheme(),
	}).SetupWithManager(mgr); err != nil {
		ctrl.Log.Error(err, "setup controller")
		os.Exit(1)
	}
	ctrl.Log.Info("wb-operator running")
	if err := mgr.Start(ctrl.SetupSignalHandler()); err != nil {
		ctrl.Log.Error(err, "manager")
		os.Exit(1)
	}
}
