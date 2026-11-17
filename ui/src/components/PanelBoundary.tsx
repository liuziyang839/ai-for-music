// Keeps one panel's render error from unmounting the whole app: the panel shows a short
// notice with a retry, everything else (transport, arranger, other tabs) keeps working.
import { Component, type ReactNode } from "react";

export class PanelBoundary extends Component<{ name: string; children: ReactNode }, { error: Error | null }> {
  state = { error: null as Error | null };
  static getDerivedStateFromError(error: Error) { return { error }; }
  componentDidCatch(error: Error) { console.error(`[${this.props.name}]`, error); }
  render() {
    const { error } = this.state;
    if (!error) return this.props.children;
    return <div className="panel-crash" role="alert">
      <strong>这个面板出错了</strong>
      <span>其他部分不受影响，工程也没有改动。可以重试，或先切到别的面板。</span>
      <code>{error.message}</code>
      <button className="btn small" onClick={() => this.setState({ error: null })}>重试</button>
    </div>;
  }
}
