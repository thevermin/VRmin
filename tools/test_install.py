"""Check the actual Lab script with fake tools. No hardware or network needed."""
from pathlib import Path
import os,subprocess,tempfile,shutil
with tempfile.TemporaryDirectory() as folder:
    root=Path(folder)/'Lab with spaces'
    def fake(name,body):
        path=root/name
        path.parent.mkdir(parents=True,exist_ok=True)
        path.write_text('#!/bin/bash\n'+body+'\n')
        path.chmod(0o755)
    fake('mac/crear_app.sh','echo host >> "$LOG"')
    shutil.copy('mac/probar_lab.sh',root/'mac')
    fake('jdk/bin/java','exit 0')
    fake('jdk/bin/javac','echo javac 17.0.11')
    fake('sdk/build-tools/34.0.0/aapt','echo "package: name=\'$PACKAGE\'"')
    fake('sdk/platform-tools/adb','''if [[ "$2" == get-state ]]; then echo "$STATE"; fi
if [[ "$2" == install ]]; then echo install >> "$LOG"; exit "$INSTALL_RESULT"; fi''')
    (root/'sdk/platforms/android-34').mkdir(parents=True)
    fake('Library/Caches/VRminOS/gradle-8.9/bin/gradle','''echo build >> "$LOG"
mkdir -p quest-app/app/build/outputs/apk/release
touch quest-app/app/build/outputs/apk/release/VRmin-test.apk''')
    log=root/'log'
    def run(expect,**overrides):
        log.write_text('')
        env=dict(os.environ,HOME=str(root),ANDROID_HOME=str(root/'sdk'),JAVA_HOME=str(root/'jdk'),
                 STATE='device',PACKAGE='com.vrmin.app.lab',INSTALL_RESULT='0',LOG=str(log))
        env.update(overrides)
        result=subprocess.run(['bash','mac/probar_lab.sh','todo'],cwd=root,env=env,capture_output=True)
        assert (result.returncode==0)==(not overrides),result
        assert log.read_text().splitlines()==expect,result
    run([],STATE='unauthorized')
    run(['build'],PACKAGE='com.vrmin.app')
    run(['build','install'],INSTALL_RESULT='1')
    run(['build','install','host'])
    print('USB, package isolation, failed installation and order passed')
