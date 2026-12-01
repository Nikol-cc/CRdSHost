const {readFileSync}=require('node:fs');
const assert=require('node:assert/strict');
const yaml=readFileSync('.github/workflows/ci-report.yml','utf8');
const script=yaml.split('          script: |\n')[1].split('\n').map(l=>l.slice(12)).join('\n');
const execute=new (Object.getPrototypeOf(async()=>{}).constructor)('context','github',script);
async function check(opts={}) {
 const sha='a'.repeat(40), writes=[];
 const run={event:'pull_request',status:'completed',path:'.github/workflows/build.yml',
 repository:{full_name:'Nikol-cc/CRdSHost'},head_sha:sha,id:42,run_attempt:2,
 pull_requests:opts.fallback?[]:[{number:5}],conclusion:'success',html_url:'https://github.com/run/42',...opts.run};
 const pr={number:5,state:'open',base:{repo:{full_name:'Nikol-cc/CRdSHost'}},head:{sha:opts.stale?'b'.repeat(40):sha}};
 const jobs=['windows','linux'].map(name=>({name,status:'completed',conclusion:'success'}));
 if(opts.jobs) opts.jobs(jobs);
 const github={rest:{repos:{listPullRequestsAssociatedWithCommit:'pulls'},actions:{listJobsForWorkflowRunAttempt:'jobs'},pulls:{get:async()=>({data:pr})},issues:{
 listComments:'comments',createComment:async x=>writes.push(x),updateComment:async x=>writes.push(x)}},
 paginate:async(method,args)=>{
 if(method==='jobs'){assert.equal(args.attempt_number,2);return jobs;}
 if(method==='pulls') return [{number:5}];
 if(method==='comments')return opts.existing?[{id:9,user:{login:'github-actions[bot]'},body:'<!-- crds-ci-report:42 -->'}]:[];
 throw Error(method);
 }};
 await execute({repo:{owner:'Nikol-cc',repo:'CRdSHost'},payload:{workflow_run:run}},github);
 return writes;
}
(async()=>{
 assert.match((await check())[0].body,/^\[CI → Claude\]\[汇报\] CI：windows ✅ linux ✅ head aaaaaaa\n/);
 for(const conclusion of ['failure','cancelled','skipped','timed_out','neutral','action_required',null]){
 const w=await check({jobs:j=>j[0].conclusion=conclusion,run:{conclusion:'failure'}});
 assert.ok(!w[0].body.startsWith('[CI → Claude][汇报] CI：windows ✅'));
 }
 assert.match((await check({jobs:j=>j.pop()}))[0].body,/linux ⚠️ missing/);
 assert.match((await check({jobs:j=>j[0].status='in_progress'}))[0].body,/windows ⚠️ in_progress/);
 assert.equal((await check({stale:true})).length,0);
 assert.equal((await check({run:{event:'push'}})).length,0);
 assert.equal((await check({run:{status:'in_progress'}})).length,0);
 assert.equal((await check({run:{path:'other.yml'}})).length,0);
 assert.equal((await check({fallback:true})).length,1);
 assert.equal((await check({existing:true}))[0].comment_id,9);
 assert.match((await check({run:{conclusion:'cancelled'}}))[0].body.split('\n')[0],/run cancelled/);
 assert.ok(!yaml.includes('checkout@'));
 assert.match(yaml,/actions: read\n      pull-requests: write/);
 console.log('PASS: success/failure/cancellation/skipping/stale-head/deduplication scenarios; actual inline script executed with mocked GitHub API. No real CI run.');
})().catch(e=>{console.error(e);process.exit(1)});


