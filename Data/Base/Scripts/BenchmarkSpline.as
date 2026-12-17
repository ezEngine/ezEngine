// Place on the follower alongside a Follow Spline component configured with Running off and Mode Once.
// If the follower has a camera, leave that component inactive; it is enabled when the benchmark starts.
// Other animation components on the same object must not send AnimationReachedEnd during the run.
class ScriptObject : ezAngelScriptClass
{
    private bool m_bBenchmarkRunning = false;

    void OnMsgBenchmarkStart(ezMsgBenchmarkStart@ msg)
    {
        ezFollowSplineComponent@ follower;
        if (!GetOwner().TryGetComponentOfBaseType(@follower))
        {
            ezLog::Error("BenchmarkSpline requires a Follow Spline component on the same object.");
            return;
        }

        ezBenchmark::RegisterSequence();
        m_bBenchmarkRunning = true;
        follower.SetDirectionForwards(true);
        follower.SetCurrentDistance(follower.StartDistance);
        follower.Running = true;

        ezCameraComponent@ camera;
        if (GetOwner().TryGetComponentOfBaseType(@camera))
        {
            camera.Active = true;
        }
    }

    void OnMsgAnimationReachedEnd(ezMsgAnimationReachedEnd@ msg)
    {
        if (m_bBenchmarkRunning)
        {
            m_bBenchmarkRunning = false;
            ezBenchmark::FinishSequence();
        }
    }
}
