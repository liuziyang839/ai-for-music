"""Headless regression for the shared native text-save writer (no file dialogs)."""
import argparse
from pathlib import Path
from test_v3 import ROOT, native_host


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, default=ROOT / 'app/AIForMusic.exe')
    args = parser.parse_args()
    params = {'suggestedName': 'Score', 'extension': 'musicxml', 'text': '<score>中文 & music</score>\n'}
    with native_host(args.exe, inputs=True) as host:
        before = host.read()
        assert host.edit('file.save_text', params) == {'cancelled': True}
        project = Path(before['projectPath'])
        if project.suffix: project = project.parent
        target = project / 'score.txt'
        result = host.edit('file.save_text', {**params, 'testPath': str(target)})
        actual = Path(result['path'])
        assert actual.suffix == '.musicxml'
        assert actual.read_text(encoding='utf8') == params['text']
        host.edit('file.save_text', {**params, 'text': 'replacement', 'testPath': str(target)})
        assert actual.read_text(encoding='utf8') == 'replacement'
        for bad in [
            {**params, 'extension': '../exe'},
            {**params, 'testPath': str(Path('C:/Windows/score-model-system.musicxml'))},
            {**params, 'testPath': 'relative.musicxml'},
            {**params, 'text': 123},
        ]:
            assert not host.client.request('file.save_text', bad)['ok'], bad
        after = host.read()
        assert after['revision'] == before['revision']
        assert after['undo'] == before['undo'] and after['redo'] == before['redo']
    with native_host(args.exe) as host:
        assert not host.client.request('file.save_text', {**params, 'testPath': str(target)})['ok']
    print('file.save_text: cancel, UTF-8, suffix, replacement, protected paths, validation, history and test guard: ok')

if __name__ == '__main__':
    main()
